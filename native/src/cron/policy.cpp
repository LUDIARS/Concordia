// Domain: parttimer-review-scheduling
#include "cron/policy.hpp"

#include "cron/schedule.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <stdexcept>

namespace concordia::cron {

namespace {

constexpr std::size_t kPostMax = 1900;
constexpr std::string_view kZeroWidth = "\xE2\x80\x8B";
constexpr std::string_view kHidden = "[redacted]";

bool alpha(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
bool alnum(char c) { return alpha(c) || (c >= '0' && c <= '9'); }
bool word(char c) { return alnum(c) || c == '_'; }

std::size_t letter_length(std::string_view text, std::size_t at) {
	const auto lead = static_cast<unsigned char>(text[at]);
	return std::min(text.size() - at, lead < 0x80 ? std::size_t{1} : lead < 0xE0 ? std::size_t{2} : lead < 0xF0 ? std::size_t{3} : std::size_t{4});
}
//空白 (JS の \s) ならそのバイト数、違えば 0
std::size_t space(std::string_view text, std::size_t at) {
	const auto length = letter_length(text, at);
	return lapilli::text::js_trim(text.substr(at, length)).empty() ? length : 0;
}
bool prefix_at(std::string_view text, std::size_t at, std::string_view prefix, bool ignore_case) {
	const auto part = text.substr(at, prefix.size());
	return ignore_case ? lapilli::text::ascii_iequals(part, prefix) : part == prefix;
}

//at から始まる一致の終わり。無ければ npos。begin は残す先頭の長さを変えるとき使う
template <class Match>
std::string replace_all(const std::string& text, Match match) {
	std::string out;
	for (std::size_t at = 0; at < text.size();) {
		if (const auto end = match(text, at); end != std::string::npos) {
			out += kHidden;
			at = end;
			continue;
		}
		const auto length = letter_length(text, at);
		out.append(text, at, length);
		at += length;
	}
	return out;
}

std::string hide_emails(const std::string& text) {
	const auto local = [](char c) { return alnum(c) || c == '.' || c == '_' || c == '%' || c == '+' || c == '-'; };
	const auto domain = [](char c) { return alnum(c) || c == '.' || c == '-'; };
	return replace_all(text, [&](const std::string& s, std::size_t at) {
		//名前の並びの頭からだけ見る (前の文字が名前の一部なら、もう見た並び)
		if (!local(s[at]) || (at > 0 && local(s[at - 1]))) return std::string::npos;
		auto mark = at;
		while (mark < s.size() && local(s[mark])) ++mark;
		if (mark >= s.size() || s[mark] != '@') return std::string::npos;
		auto stop = mark + 1;
		while (stop < s.size() && domain(s[stop])) ++stop;
		for (auto dot = stop; dot-- > mark + 2;) {
			if (s[dot] != '.') continue;
			auto end = dot + 1;
			while (end < stop && alpha(s[end])) ++end;
			if (end - dot > 2) return end;
		}
		return std::string::npos;
	});
}

std::string hide_tokens(const std::string& text) {
	static constexpr std::string_view kPrefixes[] = {"ghp_", "gho_", "ghu_", "ghs_", "ghr_", "github_pat_", "sk-", "xoxa-", "xoxb-", "xoxp-", "xoxr-", "AKIA"};
	return replace_all(text, [](const std::string& s, std::size_t at) {
		if (at > 0 && word(s[at - 1])) return std::string::npos;
		for (const auto prefix : kPrefixes) {
			if (!prefix_at(s, at, prefix, false)) continue;
			auto end = at + prefix.size();
			while (end < s.size() && (word(s[end]) || s[end] == '-')) ++end;
			if (end - at - prefix.size() >= 8) return end;
		}
		return std::string::npos;
	});
}

std::string hide_bearer(const std::string& text) {
	return replace_all(text, [](const std::string& s, std::size_t at) {
		if (!prefix_at(s, at, "Bearer", true) || (at > 0 && word(s[at - 1]))) return std::string::npos;
		auto value = at + 6;
		while (value < s.size() && space(s, value)) value += space(s, value);
		auto end = value;
		while (end < s.size() && !space(s, end)) end += letter_length(s, end);
		return value > at + 6 && end > value ? end : std::string::npos;
	});
}

//?token=… と &key=… の値
std::string hide_query(const std::string& text) {
	static constexpr std::string_view kNames[] = {"token=", "key=", "secret=", "sig=", "signature=", "access_token="};
	return replace_all(text, [](const std::string& s, std::size_t at) {
		const bool after = std::any_of(std::begin(kNames), std::end(kNames), [&](std::string_view name) {
			return at > name.size() && prefix_at(s, at - name.size(), name, true) && (s[at - name.size() - 1] == '?' || s[at - name.size() - 1] == '&');
		});
		if (!after) return std::string::npos;
		auto end = at;
		while (end < s.size() && s[end] != '&' && !space(s, end)) end += letter_length(s, end);
		return end > at ? end : std::string::npos;
	});
}

//https://user:pass@ の user:pass
std::string hide_credentials(const std::string& text) {
	return replace_all(text, [](const std::string& s, std::size_t at) {
		const auto after = [&](std::string_view scheme) { return at >= scheme.size() && prefix_at(s, at - scheme.size(), scheme, true); };
		if (!after("http://") && !after("https://")) return std::string::npos;
		const auto run = [&](std::size_t from, bool colon) {
			while (from < s.size() && s[from] != '/' && s[from] != '@' && (colon || s[from] != ':') && !space(s, from)) from += letter_length(s, from);
			return from;
		};
		const auto user = run(at, false);
		if (user == at || user >= s.size() || s[user] != ':') return std::string::npos;
		const auto end = run(user + 1, true);
		return end > user + 1 && end < s.size() && s[end] == '@' ? end : std::string::npos;
	});
}

std::string defuse(std::string_view text) {
	std::string out;
	for (std::size_t at = 0; at < text.size(); ++at) {
		if (prefix_at(text, at, "http://", true) || prefix_at(text, at, "https://", true)) {
			const auto colon = text.find(':', at);
			out.append(text.substr(at, colon - at + 1)).append(kZeroWidth).append("//");
			at = colon + 2;
			continue;
		}
		out += text[at];
		if (text[at] == '@' || (text[at] == '<' && at + 1 < text.size() && std::string_view("@#:&!").find(text[at + 1]) != std::string_view::npos)) out += kZeroWidth;
	}
	return out;
}

std::vector<std::string> items_of(const Json& detail) {
	std::vector<std::string> out;
	if (!detail.is_object() || !detail.contains("items") || !detail.at("items").is_array()) return out;
	for (const auto& item : detail.at("items")) {
		auto text = item.is_string() ? item.get<std::string>() : lapilli::json::stringify(item);
		if (!lapilli::text::js_trim(text).empty()) out.push_back(std::move(text));
	}
	return out;
}
std::string code(std::string id) {
	std::erase(id, '`');
	return "`" + id + "`";
}

} // namespace

const std::vector<std::string>& agents() {
	static const std::vector<std::string> kAgents = {"dots", "duet", "muse", "grok", "gemini"};
	return kAgents;
}
bool is_agent(std::string_view name) { return std::find(agents().begin(), agents().end(), name) != agents().end(); }

AgentChoice parse_agent(const Json& raw) {
	if (raw.is_null()) return {};
	if (!raw.is_string()) return {std::nullopt, "agent must be a string"};
	const auto value = lapilli::text::js_trim(raw.get<std::string>());
	if (value.empty()) return {};
	if (is_agent(value)) return {value, ""};
	return {std::nullopt, "agent must be one of \"\", " + lapilli::text::js_join(agents(), ", ")};
}

std::string dedupe_key(std::string_view job, std::string_view target, std::int64_t fired_at) {
	return std::string(kDedupePrefix) + std::string(job) + ":" + (target.empty() ? "-" : std::string(target)) + ":" + jst_minute(fired_at);
}

std::string scrub_text(std::string text) { return hide_credentials(hide_query(hide_bearer(hide_tokens(hide_emails(text))))); }

Json scrub(const Json& value) {
	if (value.is_string()) return scrub_text(value.get<std::string>());
	if (value.is_array()) {
		Json out = Json::array();
		for (const auto& item : value) out.push_back(scrub(item));
		return out;
	}
	if (!value.is_object()) return value;
	Json out = Json::object();
	for (const auto& [key, item] : value.items()) out[key] = scrub(item);
	return out;
}

Json fit_params(const Json& envelope, Json data, std::size_t limit) {
	std::int64_t dropped = 0;
	const auto size = [](const Json& value) { return lapilli::json::stringify(value).size(); };
	for (;;) {
		auto out = envelope;
		out["data"] = data;
		if (dropped > 0) out["data"]["truncated"] = dropped;
		if (size(out) <= limit) return out;
		Json* longest = nullptr;
		std::size_t most = 0;
		for (auto& [key, item] : data.items()) {
			if (!item.is_array() || item.empty() || size(item) <= most) continue;
			most = size(item);
			longest = &item;
		}
		if (!longest) throw std::runtime_error("instruction params exceed " + std::to_string(limit) + " bytes even after truncation");
		longest->erase(longest->size() - 1);
		++dropped;
	}
}

std::string iso_seconds(std::int64_t ms) { return shared::format_iso_ms(ms).substr(0, 19) + "Z"; }

std::string canonical_json(const Json& value) {
	std::string out;
	if (value.is_array()) {
		for (const auto& item : value) out += (out.empty() ? "" : ",") + canonical_json(item);
		return "[" + out + "]";
	}
	if (!value.is_object()) return lapilli::json::stringify(value);
	std::vector<std::string> keys;
	for (const auto& [key, item] : value.items()) keys.push_back(key);
	std::sort(keys.begin(), keys.end(), lapilli::text::JsLess{});
	for (const auto& key : keys) out += (out.empty() ? "" : ",") + lapilli::json::stringify(Json(key)) + ":" + canonical_json(value.at(key));
	return "{" + out + "}";
}

std::string clip(std::string_view text, std::size_t max, std::string_view tail) {
	std::size_t count = 0;
	std::size_t cut = 0;	//tail の分を空けた切る場所
	for (std::size_t at = 0; at < text.size(); at += letter_length(text, at)) {
		if (count == (tail.empty() ? max : max - 1)) cut = at;
		if (++count > max) return std::string(text.substr(0, cut)) + std::string(tail);
	}
	return std::string(text);
}

std::int64_t deadline(const Delivery& delivery, std::int64_t limit_minutes) {
	const auto waited = delivery.last_sent_at + limit_minutes * 60'000 * delivery.sends / 6;
	return delivery.acked_at ? std::max(waited, *delivery.acked_at + kAckWaitMs) : waited;
}
Next judge(const Delivery& delivery, std::int64_t now, std::int64_t limit_minutes) {
	if (now < deadline(delivery, limit_minutes)) return Next::wait;
	return delivery.sends < kMaxSends ? Next::resend : Next::give_up;
}

std::string neutralize_line(std::string_view text, std::size_t max) {
	std::string flat;
	for (std::size_t at = 0; at < text.size();) {
		if (const auto gap = space(text, at)) {
			if (!flat.ends_with(' ')) flat += ' ';
			at += gap;
			continue;
		}
		const auto length = letter_length(text, at);
		flat.append(text.substr(at, length));
		at += length;
	}
	return defuse(clip(lapilli::text::js_trim(flat), max));
}

std::string agent_label(std::string_view agent) {
	if (agent == "muse") return "Muse";
	if (agent == "dots") return "dots";
	if (agent == "duet") return "Duet";
	if (agent == "grok") return "Grok";
	if (agent == "gemini") return "Gemini";
	return neutralize_line(agent, 32);
}

std::string result_post(std::string_view kind, const ResultView& view) {
	const auto who = agent_label(view.agent);
	const auto title = neutralize_line(view.title, 200);
	if (view.status == "failed") return clip("❌ **" + title + "** — " + who + " が失敗: " + neutralize_line(view.summary, 400) + " " + code(view.id), kPostMax);
	auto out = "🤖 **" + title + "** — " + who + " の" + std::string(kind) + " " + code(view.id) + "\n> " + neutralize_line(view.summary, 400);
	const auto items = items_of(view.detail);
	for (std::size_t i = 0; i < std::min<std::size_t>(items.size(), 10); ++i) out += "\n- " + neutralize_line(items[i], 200);
	if (items.size() > 10) out += "\n- …ほか " + std::to_string(items.size() - 10) + " 件";
	if (!view.application) out += "\n書き込み・PR はしていません (提案の投稿まで)。";
	return clip(out, kPostMax);
}

std::string give_up_post(const Json& row, int sends) {
	const auto params = lapilli::json::try_parse(row.at("params").get<std::string>()).value_or(Json::object());
	std::string mail;
	if (params.value("job", "") == "quaestor-mail-sweep") {
		const auto data = params.value("data", Json::object());
		const auto status = data.value("sweep_status", Json(nullptr));
		mail = " メール取り込み: " + (status == Json("completed") ? "実行済み (取得 " + (data.contains("fetched") && data.at("fetched").is_number() ? lapilli::json::stringify(data.at("fetched")) : std::string("不明")) + " 件)"
			: status == Json("disabled") ? std::string("無効") : status == Json("failed") ? std::string("失敗") : std::string("結果不明")) + "。";
	}
	return clip("❌ **" + neutralize_line(row.at("title").get<std::string>(), 200) + "** — " + agent_label(row.at("agent").get<std::string>()) + " 宛ての指令 " + code(row.at("id").get<std::string>()) +
		" に " + std::to_string(sends) + " 回送っても結果が返りませんでした。この回は失敗として閉じました。" + mail, kPostMax);
}

std::string prepare_failure_post(std::string_view title, std::string_view job, int tries) {
	return "❌ **" + neutralize_line(title, 200) + "** — 渡す材料を " + std::to_string(tries) + " 回集めようとして失敗したため、この回は出しませんでした (ジョブ: " + std::string(job) + ")。詳細は Concordia のログを確認してください。";
}

} // namespace concordia::cron
