// Domain: team-discussion-conversation
#include "discussion/notice.hpp"

#include "chat_relay/surface.hpp"
#include "shared/iso_time.hpp"
#include "shared/number_text.hpp"
#include "shared/unicode.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::discussion {

using teams::ChannelType;
using teams::DiscordError;

namespace {

constexpr std::int64_t kHistoryClockMarginMs = 10'000;
constexpr std::int64_t kUnknownMessage = 10008;
constexpr std::int64_t kNotAuthor = 50005;
constexpr std::int64_t kMissingPermissions = 50013;

std::string replace_all(std::string text, std::string_view from, std::string_view to) {
	for (auto at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) text.replace(at, from.size(), to);
	return text;
}

using Text = std::u32string;

bool starts_at(const Text& text, std::size_t at, std::u32string_view part) { return at + part.size() <= text.size() && std::u32string_view(text).substr(at, part.size()) == part; }

//手前の、空白で切れない並びの始まり
std::size_t run_start(const Text& text, std::size_t end) {
	while (end > 0 && !is_js_space(text[end - 1])) --end;
	return end;
}

//手前が URL の中か。bracketed なら「<https://」は URL と見ず、min は :// の後ろに要る字数
bool in_url(const Text& text, std::size_t at, bool skip_bracketed, std::size_t min) {
	for (auto from = run_start(text, at); from < at; ++from) {
		for (const std::u32string_view scheme : {U"https://", U"http://"}) {
			if (starts_at(text, from, scheme) && from + scheme.size() + min <= at && !(skip_bracketed && from > 0 && text[from - 1] == U'<')) return true;
		}
	}
	return false;
}

//<scheme:/… の中か (single なら scheme は 1 文字)
bool in_bracketed_link(const Text& text, std::size_t at, bool single) {
	for (auto from = run_start(text, at); from < at; ++from) {
		if (text[from] != U'<') continue;
		auto name = from + 1;
		while (name < at && text[name] != U':') ++name;
		if (name == from + 1 || (single && name != from + 2) || name + 2 > at || !starts_at(text, name, U":/")) continue;
		if (std::u32string_view(text).substr(name + 2, at - name - 2).find(U'>') == std::u32string_view::npos) return true;
	}
	return false;
}

//<:名前 か <a:名前 (カスタム絵文字) の後ろか。同じ行だけを見る
bool after_emoji_open(const Text& text, std::size_t at) {
	for (auto from = at; from > 0; --from) {
		const auto c = text[from - 1];
		if (c == U'\n' || c == U'\r' || c == 0x2028 || c == 0x2029) return false;
		if (c != U'<') continue;
		for (const std::u32string_view open : {U"<:", U"<a:"}) {
			if (starts_at(text, from - 1, open) && from - 1 + open.size() + 1 <= at) return true;
		}
	}
	return false;
}

//:123> (絵文字の ID の終わり) が続くか
bool emoji_close_follows(const Text& text, std::size_t at) {
	if (at >= text.size() || text[at] != U':') return false;
	auto end = at + 1;
	while (end < text.size() && text[end] >= U'0' && text[end] <= U'9') ++end;
	return end > at + 1 && end < text.size() && text[end] == U'>';
}

//斜体の印 1 つ。印の後ろが 2 つの印なら、開きと閉じを交互に扱う
Text escape_italic(const Text& text, char32_t mark, const std::function<bool(std::size_t)>& skipped) {
	Text out;
	int pairs = 0;
	for (std::size_t at = 0; at < text.size();) {
		const auto next = at + 1;
		const bool pair = next + 1 < text.size() && text[next] == mark && text[next + 1] == mark;
		const bool single = next >= text.size() || text[next] != mark;
		if (text[at] != mark || (at > 0 && text[at - 1] == mark) || (!pair && !single) || skipped(at)) {
			out += text[at++];
			continue;
		}
		if (pair) {
			const Text both(2, mark);
			const Text escaped{U'\\', mark};
			out += ++pairs % 2 != 0 ? escaped + both : both + escaped;
			at += 3;
			continue;
		}
		out += {U'\\', mark};
		if (next < text.size()) out += text[next];
		at += 2;
	}
	return out;
}

//太字・下線の印 2 つ。3 つ続くときは、開きと閉じを交互に扱う
Text escape_double(const Text& text, char32_t mark, const std::function<bool(std::size_t)>& skipped_before, const std::function<bool(std::size_t)>& skipped_after) {
	Text out;
	int triples = 0;
	const Text escaped{U'\\', mark, U'\\', mark};
	for (std::size_t at = 0; at < text.size();) {
		if (!(text[at] == mark && at + 1 < text.size() && text[at + 1] == mark) || skipped_before(at)) {
			out += text[at++];
			continue;
		}
		if (at + 2 < text.size() && text[at + 2] == mark && !skipped_after(at + 3)) {
			const Text one(1, mark);
			out += ++triples % 2 != 0 ? one + escaped : escaped + one;
			at += 3;
		} else if (!skipped_after(at + 2)) {
			out += escaped;
			at += 2;
		} else {
			out += text[at++];
		}
	}
	return out;
}

//` か `` (3 つ以上続く物は除く)
Text escape_inline_code(const Text& text) {
	Text out;
	for (std::size_t at = 0; at < text.size();) {
		auto end = at;
		while (end < text.size() && text[end] == U'`') ++end;
		const auto count = end - at;
		if (count == 0) {
			out += text[at++];
			continue;
		}
		if (count <= 2) {
			for (std::size_t i = 0; i < count; ++i) out += U"\\`";
		} else {
			out.append(count, U'`');
		}
		at = end;
	}
	return out;
}

std::string sha_prefix(const std::string& text) { return lapilli::crypto::sha256_hex(text).substr(0, 24); }

bool is_thread(int type) { return type >= 10 && type <= 12; }
//投稿を受けられる種類 (カテゴリ・掲示板・一覧の面を除く)
bool is_sendable(int type) { return type == 0 || type == 2 || type == 5 || type == 13 || is_thread(type); }

} // namespace

std::string escape_markdown(const std::string& source) {
	auto text = shared::to_code_points(replace_all(source, "\\", "\\\\"));
	text = escape_inline_code(text);
	text = shared::to_code_points(replace_all(shared::from_code_points(text), "```", "\\`\\`\\`"));
	const auto none = [](std::size_t) { return false; };
	text = escape_italic(text, U'*', [&](std::size_t at) { return in_url(text, at, true, 0) || in_bracketed_link(text, at, false); });
	text = escape_italic(text, U'_', [&](std::size_t at) {
		return after_emoji_open(text, at) || in_url(text, at, true, 0) || in_bracketed_link(text, at, true) || emoji_close_follows(text, at + 1);
	});
	text = escape_double(text, U'*', none, none);
	text = escape_double(
		text, U'_', [&](std::size_t at) { return after_emoji_open(text, at) || in_url(text, at, false, 1); }, [&](std::size_t at) { return emoji_close_follows(text, at); });
	return replace_all(replace_all(shared::from_code_points(text), "~~", "\\~\\~"), "||", "\\|\\|");
}

std::vector<std::string> chunk_for_discord(const std::string& source, std::size_t max) {
	std::vector<std::string> out;
	auto rest = lapilli::text::to_utf16(source);
	if (rest.empty()) return out;
	if (rest.size() <= max) return {source};
	while (!rest.empty()) {
		if (rest.size() <= max) {
			out.push_back(lapilli::text::to_utf8(rest));
			break;
		}
		//空行、改行の順に、上限の半分より後ろで切る
		const auto half = max / 2;
		auto cut = rest.rfind(u"\n\n", max);
		if (cut == std::u16string::npos || cut < half) cut = rest.rfind(u'\n', max);
		if (cut == std::u16string::npos || cut < half) cut = max;
		if (cut > 1 && rest[cut - 1] >= 0xD800 && rest[cut - 1] <= 0xDBFF && rest[cut] >= 0xDC00 && rest[cut] <= 0xDFFF) --cut;
		out.push_back(lapilli::text::js_trim_end(lapilli::text::to_utf8(std::u16string_view(rest).substr(0, cut))));
		rest = lapilli::text::to_utf16(lapilli::text::js_trim_start(lapilli::text::to_utf8(std::u16string_view(rest).substr(cut))));
	}
	return out;
}

Json notice_embed(const std::string& guild_id, const std::string& channel_id, const std::string& channel_name, const std::string& content, const std::optional<std::string>& day) {
	std::string heading = "の相談要約";
	if (day) {
		const auto close = shared::format_iso_ms(shared::parse_iso_ms(*day + "T00:00:00Z").value() + 86'400'000);
		heading = *day + " (〜" + std::to_string(shared::require_integer<int>(close.substr(5, 2))) + "/" + std::to_string(shared::require_integer<int>(close.substr(8, 2))) + " 04:00)";
	}
	return Json{{"title", "#" + escape_markdown(channel_name) + " " + heading}, {"url", "https://discord.com/channels/" + guild_id + "/" + channel_id}, {"description", content}};
}

std::string part_nonce(const std::string& channel_id, const std::string& through, int part) {
	return sha_prefix("team-discussion:" + channel_id + ":" + through + ":" + std::to_string(part));
}

std::string daily_marker(const DailyKey& key, std::int64_t generation) {
	return sha_prefix(lapilli::json::stringify(Json::array({"daily-discussion", key.team_id, key.channel_id, key.day, key.part, key.notice_id, generation})));
}

bool is_definite_rejection(const DiscordError& error) { return error.status >= 400 && error.status < 500 && error.status != 408; }

teams::Channel NoticeDelivery::channel(const std::string& id, const char* unavailable, const char* unverified) const {
	std::optional<teams::Channel> found;
	try {
		found = guild_->channel(id);
	} catch (const std::exception&) {
		throw DeliveryRejected(unverified);
	}
	if (!found) throw DeliveryRejected(unavailable);
	return *found;
}

bool NoticeDelivery::allowed(const Delivery& job, const Place& place) {
	return store_.notice_channel(job.team_id) == place.notice.id &&
		   can_deliver_notice(job.team_id, store_.owner_of(place.surface.id, place.surface.parent_id), store_.notice_owner_of(place.notice.id, place.notice.parent_id), owns_team_(job.team_id));
}

std::string NoticeDelivery::send(const std::string& channel_id, const Json& embed, const std::string& nonce) const {
	const auto sent = guild_->send(channel_id, Json{{"embeds", Json::array({embed})}, {"allowed_mentions", Json{{"parse", Json::array()}}}, {"nonce", nonce}, {"enforce_nonce", true}});
	const auto id = org::text_of(sent, "id");
	if (!id) throw std::runtime_error("Discord answered without a message id");
	return *id;
}

std::optional<std::string> NoticeDelivery::find_unacknowledged(const teams::Channel& notice, const std::string& marker, std::int64_t started_at) {
	//この権限が無いと、自分の投稿があっても空の一覧が返る
	const auto bot = guild_->bot_user_id();
	if ((notice.permissions_of(guild_->info(), bot, guild_->member(bot).roles) & teams::permission::read_message_history) == 0) {
		throw std::runtime_error("The team AI notice history cannot be verified");
	}
	std::optional<std::string> before;
	while (!stopped()) {
		const auto page = guild_->messages(notice.id, before);
		for (const auto& message : page) {
			const auto* author = member(message, "author");
			const auto* embeds = member(message, "embeds");
			if (!author || org::text_of(*author, "id") != bot || !embeds || !embeds->is_array()) continue;
			const bool ours = std::any_of(embeds->begin(), embeds->end(), [&](const Json& embed) {
				const auto* footer = member(embed, "footer");
				return footer && org::text_of(*footer, "text") == marker;
			});
			if (ours) return org::text_of(message, "id");
		}
		if (page.size() < 100) return std::nullopt;
		before = org::text_of(page.back(), "id");
		if (!before || chat_relay::snowflake_ms(*before) < started_at - kHistoryClockMarginMs) return std::nullopt;
	}
	return std::nullopt;
}

std::optional<std::string> NoticeDelivery::deliver_daily(const DailyKey& key, const Place& place, const Delivery& job, const Json& embed) {
	const auto marked = [&](std::int64_t generation) {
		auto out = embed;
		out["footer"] = Json{{"text", daily_marker(key, generation)}};
		return out;
	};
	const auto edit = [&](const std::string& message_id, std::int64_t generation) {
		guild_->edit(place.notice.id, message_id, Json{{"embeds", Json::array({marked(generation)})}, {"allowed_mentions", Json{{"parse", Json::array()}}}});
	};
	if (stopped() || !allowed(job, place)) return std::nullopt;
	const auto previous = store_.part(key);
	if (previous && previous->message_id) {
		try {
			edit(*previous->message_id, previous->generation);
			return previous->message_id;
		} catch (const DiscordError& error) {
			//消えた・書き換えられない投稿だけを、新しい投稿に置き換える
			if (error.code != kUnknownMessage && error.code != kNotAuthor && error.code != kMissingPermissions) throw;
		}
	}
	if (stopped() || !allowed(job, place)) return std::nullopt;
	const bool pending = previous && !previous->message_id;
	const auto current = pending ? *previous : store_.begin_part(key, previous, now_());
	const auto marker = daily_marker(key, current.generation);
	const auto recovered = pending ? find_unacknowledged(place.notice, marker, current.started_at) : std::nullopt;
	if (stopped() || !allowed(job, place)) return std::nullopt;
	std::string message_id;
	try {
		if (recovered) {
			edit(*recovered, current.generation);
			message_id = *recovered;
		} else {
			message_id = send(place.notice.id, marked(current.generation), marker);
		}
	} catch (const DiscordError& error) {
		//最初の送信をはっきり断られたときだけ、照らし合わせずに失敗と言える
		if (!previous && is_definite_rejection(error) && error.status != 429) throw;
		throw std::runtime_error("Daily discussion delivery could not be confirmed");
	}
	store_.receive_part(key, current.generation, message_id);
	return message_id;
}

std::optional<Receipt> NoticeDelivery::deliver(const Delivery& job) {
	if (stopped()) return std::nullopt;
	const auto source = channel(job.channel_id, "Discussion channel is unavailable", "The discussion channel could not be verified");
	if (!is_sendable(source.type) || source.type == static_cast<int>(teams::ChannelType::category) || source.type == 12) throw DeliveryRejected("Discussion channel is unavailable");
	Place place;
	place.surface = is_thread(source.type) ? channel(source.parent_id.value_or(""), "Discussion scope no longer matches", "The discussion channel could not be verified") : source;
	if (stopped()) return std::nullopt;
	if (place.surface.id != job.surface_id || store_.owner_of(place.surface.id, place.surface.parent_id) != job.team_id || !owns_team_(job.team_id)) {
		throw DeliveryRejected("Discussion scope no longer matches");
	}
	const auto notice_id = store_.notice_channel(job.team_id);
	if (!notice_id || *notice_id == source.id || *notice_id == place.surface.id) throw DeliveryRejected("The team AI notice surface is unavailable");
	place.notice = channel(*notice_id, "The team AI notice channel is unavailable", "The team AI notice channel could not be verified");
	if (stopped()) return std::nullopt;
	if (!place.notice.is(ChannelType::text)) throw DeliveryRejected("The team AI notice channel is unavailable");
	if (!allowed(job, place)) throw DeliveryRejected("The team AI notice scope no longer matches");

	DailyKey key;
	static_cast<Scope&>(key) = job;
	key.day = job.day.value_or("");
	key.through = job.through;
	key.part = job.part;
	key.notice_id = place.notice.id;
	const auto chunks = chunk_for_discord(job.day ? store_.accumulate(key, job.delta) : job.delta);
	if (static_cast<std::size_t>(job.part) >= chunks.size() || chunks[static_cast<std::size_t>(job.part)].empty()) throw DeliveryRejected("The saved summary part is missing");
	const auto embed = notice_embed(guild_->id(), source.id, source.name, chunks[static_cast<std::size_t>(job.part)], job.day);
	const bool last = static_cast<std::size_t>(job.part) == chunks.size() - 1;
	if (!job.day) {
		//移行前に途中まで届けた範囲は、元の分け方と nonce で続ける
		try {
			return Receipt{send(place.notice.id, embed, part_nonce(job.channel_id, job.through, job.part)), last};
		} catch (const DiscordError& error) {
			if (is_definite_rejection(error)) throw DeliveryRejected("Discord rejected the discussion summary");
			throw;
		}
	}
	try {
		const auto id = deliver_daily(key, place, job, embed);
		return id ? std::optional(Receipt{*id, last}) : std::nullopt;
	} catch (const DiscordError& error) {
		if (is_definite_rejection(error) && job.part == 0 && error.status != 429) {
			store_.discard(key);
			throw DeliveryRejected("Discord rejected the daily discussion summary");
		}
		throw DeliveryRetryable("Daily discussion delivery will be reconciled");
	} catch (const std::exception&) {
		throw DeliveryRetryable("Daily discussion delivery will be reconciled");
	}
}

} // namespace concordia::discussion
