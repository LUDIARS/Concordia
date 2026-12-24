// Domain: auto-loop
#include "auto_loop/discord.hpp"
#include "shared/number_text.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <map>

namespace concordia::auto_loop {

using notify::InteractionContext;
using notify::InteractionReply;

namespace {

constexpr int kString = 3;
constexpr int kBoolean = 5;
constexpr std::int64_t kRetryMs = 2 * 60'000;
constexpr int kPageLimit = 100;
constexpr int kMaxPages = 10;
constexpr std::size_t kInlineReportMax = 1700;
constexpr const char* kSavedOnly = "\nいまは作業を渡せないため、保存しただけで動きません。理由は WebUI の設定 (オートループ) で確かめてください。";

std::string one_line(const std::string& text, const char* gap) {
	std::string out;
	bool broken = false;
	for (const char c : text) {
		if (c == '\r' || c == '\n') {
			broken = true;
			continue;
		}
		if (broken) out += gap;
		broken = false;
		out += c;
	}
	return broken ? out + gap : out;
}

const Json* option(const InteractionContext& context, const char* name) {
	for (const auto& item : context.options) {
		if (org::text_of(item, "name") == name && item.contains("value")) return &item.at("value");
	}
	return nullptr;
}
std::optional<std::string> text_option(const InteractionContext& context, const char* name) {
	const auto* value = option(context, name);
	return value && value->is_string() ? std::optional(value->get<std::string>()) : std::nullopt;
}

std::string answer(const CommandDeps& deps, const InteractionContext& context) {
	const auto code = text_option(context, "project");
	const auto raw_category = text_option(context, "category");
	const auto mode = text_option(context, "mode");
	if (static_cast<int>(code.has_value()) + static_cast<int>(raw_category.has_value()) + static_cast<int>(mode.has_value()) != 1) return "プロジェクト・カテゴリ・モードのどれか一つを指定してください。";
	const auto* flag = option(context, "enabled");
	if (!flag || !flag->is_boolean()) return "enabled を指定してください。";
	const bool enabled = flag->get<bool>();
	const auto done = [&](const std::string& what) { return what + "を " + (enabled ? "ON" : "OFF") + " にしました。" + (enabled && !deps.effective() ? kSavedOnly : ""); };
	if (mode) {
		if (*mode != "stampede") return "選択肢にあるモードを指定してください。";
		deps.store->set_stampede(enabled);
		return done("スタンピードモード");
	}
	if (raw_category) {
		const auto category = category_label(*raw_category);
		if (!category) return "Actio にあるカテゴリのラベルを指定してください。";
		if (!deps.store->scope().categories.contains(*category)) {
			std::vector<std::string> labels;
			try {
				labels = deps.list_categories();
			} catch (const std::exception&) {
				return "Actio のカテゴリ一覧を取得できませんでした。";
			}
			if (std::find(labels.begin(), labels.end(), *category) == labels.end()) return "Actio にあるカテゴリのラベルを指定してください。";
		}
		deps.store->set_category(*category, enabled);
		return done("カテゴリ「" + *category + "」");
	}
	const auto project = deps.projects ? deps.projects->find_by_code(*code) : std::nullopt;
	if (!project) return "登録済みのプロジェクトコードを指定してください。";
	deps.store->set_project(project->code, enabled);
	return done("[" + project->code + "] オートループ");
}

} // namespace

std::string phase_label(const std::string& phase) {
	static const std::map<std::string, std::string> kLabels = {{"unclear", "要件の回答待ち"}, {"approval", "重さの確認待ち"}, {"approved", "承認済み"}, {"answered", "回答済み"}, {"declined", "保留"},
		{"implemented", "実装済み判定"}, {"reserved", "受付中"}, {"delegated", "委託受付"}, {"pr_submitted", "PR 提出"}, {"completed", "完了"}, {"failed", "失敗・要確認"}, {"preflight_ready", "事前点検済み"},
		{"preflight_needed", "判断カードの空き待ち"}, {"preconfirm", "着手前の人間の判断待ち"}, {"preflight_confirmed", "人間の承認済み"}, {"stopping", "停滞の打ち切り確認中"}, {"timed_out", "停滞により打ち切り"}};
	const auto it = kLabels.find(phase);
	return it == kLabels.end() ? phase : it->second;
}

std::string report_text(const std::vector<ReportLine>& lines) {
	std::vector<std::string> out;
	for (const auto& line : lines) out.push_back("[" + line.project + "] " + one_line(line.title, " ") + " (" + line.reference + ")\n  " + phase_label(line.phase) + " — " + one_line(line.detail, " / "));
	return lapilli::text::js_join(out, "\n");
}

notify::SlashCommand command(CommandDeps deps) {
	notify::SlashCommand out;
	out.name = "auto-loop";
	out.description = "オートループの対象を切り替える";
	out.options = Json::array({Json{{"type", kBoolean}, {"name", "enabled"}, {"description", "有効にする"}, {"required", true}},
		Json{{"type", kString}, {"name", "project"}, {"description", "プロジェクトコード"}, {"required", false}},
		Json{{"type", kString}, {"name", "category"}, {"description", "Actio カテゴリのラベル"}, {"required", false}},
		Json{{"type", kString}, {"name", "mode"}, {"description", "モード (スタンピード: 全プロジェクトを新しい順に 5 件同時)"}, {"required", false},
			{"choices", Json::array({Json{{"name", "スタンピード"}, {"value", "stampede"}}})}}});
	out.defer = true;	//Actio のカテゴリの一覧を読むことがある
	out.guard = [allowed = deps.allowed](const InteractionContext& context) -> std::optional<InteractionReply> {
		if (allowed && allowed(context.user_id)) return std::nullopt;
		return InteractionReply{"オートループを操作する権限がありません。", true, Json::array()};
	};
	out.run = [deps = std::move(deps)](const InteractionContext& context) { return InteractionReply{answer(deps, context), true, Json::array()}; };
	return out;
}

// ---- 報告 ----

Reporter::Search Reporter::search(const std::string& channel_id, std::int64_t started_at, const std::string& marker) {
	if (!bot_id_) bot_id_ = deps_.rest->current_user_id();
	if (!bot_id_) return {};
	std::string before;
	for (int page = 0; page < kMaxPages; ++page) {
		const auto got = deps_.rest->call("GET", "/channels/" + channel_id + "/messages?limit=" + std::to_string(kPageLimit) + (before.empty() ? "" : "&before=" + before), std::nullopt);
		if (!got.ok || !got.body || !got.body->is_array()) return {};
		for (const auto& message : *got.body) {
			const auto id = org::text_of(message, "id").value_or("");
			const auto author = message.contains("author") ? org::text_of(message.at("author"), "id") : std::nullopt;
			if (author == bot_id_ && org::text_of(message, "content").value_or("").starts_with(marker)) return {Found::Yes, id};
			before = id;
		}
		if (got.body->size() < static_cast<std::size_t>(kPageLimit)) return {Found::No, ""};
		//Discord の ID は作られた時刻を含む
		if (!notify::is_snowflake(before)) return {};
		const auto created = static_cast<std::int64_t>(shared::require_integer<unsigned long long>(before) >> 22) + 1420070400000LL;
		if (created < started_at - 60'000) return {Found::No, ""};
	}
	//前の試行の時刻まで届かなかった。二重に送るより待つ
	return {};
}

void Reporter::send_once(const std::string& key, const std::string& marker, const std::function<std::optional<std::string>(const std::string&)>& send) {
	const auto old = store_.delivery(key);
	if (old && old->message_id) return;
	const auto channel = old ? std::optional(old->channel_id) : deps_.channel_id();
	if (!channel || !notify::is_snowflake(*channel)) return;
	if (old) {
		const auto now = store_.clock().now_ms();
		if (now - old->started_at < kRetryMs) return;
		const auto seen = search(*channel, old->started_at, marker);
		if (seen.found == Found::Yes) return store_.delivered(key, seen.message_id);
		if (seen.found == Found::Unknown || !store_.retry_delivery(key, old->started_at)) return;
	} else if (!store_.reserve_delivery(key, *channel)) {
		return;
	}
	if (const auto id = send(*channel)) store_.delivered(key, *id);
	else if (deps_.log) deps_.log("auto-loop: the Discord report was not confirmed (" + key + ")");
}

std::optional<std::string> Reporter::post(const std::string& channel_id, const std::string& key, const std::string& content, const std::optional<std::string>& file_name, const std::string& file) const {
	Json payload{{"content", content}, {"allowed_mentions", Json{{"parse", Json::array()}}}, {"nonce", lapilli::crypto::sha256_hex("auto-loop:" + channel_id + ":" + key).substr(0, 24)}, {"enforce_nonce", true}};
	const auto path = "/channels/" + channel_id + "/messages";
	notify::DiscordCallResult sent;
	if (file_name) {
		payload["attachments"] = Json::array({Json{{"id", 0}, {"filename", *file_name}}});
		sent = deps_.rest->call_multipart("POST", path, payload, {{"files[0]", *file_name, "text/plain; charset=utf-8", file}});
	} else {
		sent = deps_.rest->call("POST", path, payload);
	}
	return sent.ok && sent.body ? org::text_of(*sent.body, "id") : std::nullopt;
}

void Reporter::deliver() {
	if (!deps_.rest) return;
	using lapilli::text::js_slice;
	for (const auto& row : store_.tasks({"implemented"})) {
		const auto key = "implemented:" + row.reference + ":" + row.version;
		const auto marker = "オートループ 実装済み判定 " + row.reference + " (" + row.version.substr(0, 12) + ")";
		send_once(key, marker, [&](const std::string& channel) {
			return post(channel, key, js_slice(marker + "\n" + row.project + " " + row.title + "\n根拠\n" + row.detail + "\nActio で完了を判断してください。", 0, 1900), std::nullopt, "");
		});
	}
	for (const auto& date : store_.report_dates(business_date(store_.clock().now_ms()))) {
		const auto marker = "オートループ日報 " + date;
		send_once("day:" + date, marker, [&](const std::string& channel) {
			auto body = report_text(store_.report(date));
			if (body.empty()) body = "処理したタスクは 0 件でした。";
			if (lapilli::text::js_length(body) < kInlineReportMax) return post(channel, date, marker + "\n\n" + body, std::nullopt, "");
			return post(channel, date, marker, "auto-loop-" + date + ".txt", body);
		});
	}
}

} // namespace concordia::auto_loop
