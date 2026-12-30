// Domain: sprint-dialogues
#include "sprints/delivery.hpp"

#include "shared/number_text.hpp"
#include "sprints/card.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <map>

namespace concordia::sprints {

namespace {

constexpr const char* kForumTopic = "Concordia sprint dialogues v1";
constexpr int kForumType = 15;
constexpr int kMaxPages = 20;
constexpr std::size_t kPage = 100;
constexpr long long kMaxText = 1700;

//作られなかったとはっきり分かる断り (届かなかった・時間切れは分からない)
bool is_definite_rejection(const std::exception& error) {
	const auto* discord = dynamic_cast<const teams::DiscordError*>(&error);
	return discord && discord->status >= 400 && discord->status < 500 && discord->status != 408;
}

Thread to_thread(const Json& row) {
	const auto meta = row.value("thread_metadata", Json::object());
	return {org::text_of(row, "id").value_or(""), org::text_of(row, "name").value_or(""), meta.value("archived", Json(false)) == true};
}

bool is_own_post(const Json& message, const std::string& bot_id) {
	return !org::text_of(message, "webhook_id") && org::text_of(message.value("author", Json::object()), "id") == bot_id;
}

//投稿の二重を Discord の側でも防ぐ番号 (印の sha256 の先頭 64 ビット)
std::string nonce_of(const std::string& marker) {
	return std::to_string(shared::require_integer<unsigned long long>(lapilli::crypto::sha256_hex(marker).substr(0, 16), 16));
}

} // namespace

Json ForumRest::request(const std::string& method, const std::string& path, const std::optional<Json>& body) const {
	const auto result = rest_->call(method, path, body);
	if (!result.ok) throw teams::DiscordError(result);
	return result.body.value_or(Json(nullptr));
}

std::string ForumRest::bot_user_id() const { return teams::Guild(rest_, guild_id_).bot_user_id(); }

std::vector<Json> ForumRest::forums() const {
	std::vector<Json> out;
	for (const auto& row : request("GET", "/guilds/" + guild_id_ + "/channels")) {
		if (row.value("type", 0) == kForumType) out.push_back(row);
	}
	return out;
}

std::string ForumRest::create_forum(const std::string& name, const std::string& topic, const std::optional<std::string>& parent_id) const {
	Json body{{"type", kForumType}, {"name", name}, {"topic", topic}};
	if (parent_id) body["parent_id"] = *parent_id;
	return request("POST", "/guilds/" + guild_id_ + "/channels", body).at("id").get<std::string>();
}

std::optional<Thread> ForumRest::thread(const std::string& thread_id, const std::string& forum_id) const {
	const auto row = request("GET", "/channels/" + thread_id);
	if (org::text_of(row, "guild_id") != guild_id_ || org::text_of(row, "parent_id") != forum_id || !row.contains("thread_metadata")) return std::nullopt;
	return to_thread(row);
}

std::vector<Thread> ForumRest::threads_named(const std::string& forum_id, const std::string& suffix) const {
	std::map<std::string, Thread> found;
	const auto collect = [&](const Json& rows) {
		for (const auto& row : rows) {
			auto thread = to_thread(row);
			if (org::text_of(row, "parent_id") == forum_id && thread.name.ends_with(suffix)) found.insert_or_assign(thread.id, thread);
		}
	};
	collect(request("GET", "/guilds/" + guild_id_ + "/threads/active").at("threads"));
	std::string before;
	for (int page = 0; page < kMaxPages; ++page) {
		const auto archived = request("GET", "/channels/" + forum_id + "/threads/archived/public?limit=" + std::to_string(kPage) + before);
		collect(archived.at("threads"));
		if (archived.value("has_more", Json(false)) != true) {
			std::vector<Thread> out;
			for (auto& [id, thread] : found) out.push_back(std::move(thread));
			return out;
		}
		const auto& last = archived.at("threads").empty() ? Json::object() : archived.at("threads").back().value("thread_metadata", Json::object());
		const auto at = org::text_of(last, "archive_timestamp");
		if (!at) break;
		before = "&before=" + lapilli::url::encode_uri_component(*at);
	}
	throw std::runtime_error("アーカイブの照合上限を超えました。スレッドを再作成せず確認を待っています。");
}

std::string ForumRest::create_thread(const std::string& forum_id, const std::string& name, const Json& message) const {
	return request("POST", "/channels/" + forum_id + "/threads", Json{{"name", name}, {"message", message}}).at("id").get<std::string>();
}

void ForumRest::open(const std::string& thread_id) const { request("PATCH", "/channels/" + thread_id, Json{{"archived", false}}); }

Json ForumRest::message(const std::string& thread_id, const std::string& message_id) const { return request("GET", "/channels/" + thread_id + "/messages/" + message_id); }

bool ForumRest::has_post(const std::string& thread_id, const std::string& bot_id, const std::string& suffix) const {
	std::string before;
	for (int page = 0; page < kMaxPages; ++page) {
		const auto rows = request("GET", "/channels/" + thread_id + "/messages?limit=" + std::to_string(kPage) + before);
		for (const auto& row : rows) {
			if (is_own_post(row, bot_id) && org::text_of(row, "content").value_or("").ends_with(suffix)) return true;
		}
		if (rows.size() < kPage) return false;
		before = "&before=" + rows.back().at("id").get<std::string>();
	}
	throw std::runtime_error("配達履歴の照合上限を超えました。二重配達を防ぐため確認待ちです。");
}

void ForumRest::edit(const std::string& thread_id, const std::string& message_id, const Json& message) const {
	request("PATCH", "/channels/" + thread_id + "/messages/" + message_id, message);
}

void ForumRest::send(const std::string& thread_id, const Json& message, const std::optional<std::string>& attachment) const {
	const auto path = "/channels/" + thread_id + "/messages";
	if (!attachment) {
		request("POST", path, message);
		return;
	}
	const auto result = rest_->call_multipart("POST", path, message, {{"files[0]", "sprint-reply.txt", "text/plain; charset=utf-8", *attachment}});
	if (!result.ok) throw teams::DiscordError(result);
}

void Delivery::record_failure(const std::string& dialogue_id, const std::exception& error) {
	deps_.ledger->delivery_error(dialogue_id, is_definite_rejection(error) ? "failed" : "unknown", std::string("Error: ") + error.what());
}

std::string Delivery::ensure_forum() {
	auto& ledger = *deps_.ledger;
	const auto& rest = *deps_.forum;
	const auto saved = ledger.surface(rest.guild_id());
	std::vector<std::string> marked;
	for (const auto& forum : rest.forums()) {
		if (org::text_of(forum, "topic") == kForumTopic) marked.push_back(forum.at("id").get<std::string>());
	}
	if (marked.size() > 1) throw std::runtime_error("スプリントフォーラムが複数あります。管理者による照合が必要です。");
	if (!marked.empty() && (!saved.forum_id || *saved.forum_id == marked[0])) {
		ledger.save_forum(rest.guild_id(), marked[0]);
		return marked[0];
	}
	if (deps_.stopped() || saved.forum_id || saved.intent || !ledger.claim_forum(rest.guild_id())) {
		throw std::runtime_error("フォーラム作成結果が不明です。既存のConcordia sprint dialogues v1面を確認してください。");
	}
	try {
		const auto id = rest.create_forum("スプリント", kForumTopic, deps_.parent_id());
		ledger.save_forum(rest.guild_id(), id);
		return id;
	} catch (const teams::DiscordError& error) {
		if (is_definite_rejection(error)) ledger.forum_rejected(rest.guild_id());
		throw;
	}
}

Thread Delivery::ensure_thread(const std::string& forum_id, const Dialogue& dialogue) {
	auto& ledger = *deps_.ledger;
	const auto& rest = *deps_.forum;
	if (dialogue.thread_id) {
		const auto known = rest.thread(*dialogue.thread_id, forum_id);
		if (!known) throw std::runtime_error("保存済みのスプリントスレッドを確認できません。");
		return *known;
	}
	const auto marker = "[" + dialogue.id + "]";
	const auto found = rest.threads_named(forum_id, marker);
	if (found.size() > 1) throw std::runtime_error("スプリントの既存スレッドが複数あります。照合が必要です。");
	if (!found.empty()) {
		const auto starter = rest.message(found[0].id, found[0].id);
		if (!is_own_post(starter, bot_id_) || !org::text_of(starter, "content").value_or("").ends_with("sprint-dialogue:" + dialogue.id)) {
			throw std::runtime_error("既存スレッドの作成者と受付IDを確認できません。");
		}
		ledger.save_thread(dialogue.id, rest.guild_id(), found[0].id);
		return found[0];
	}
	if (deps_.stopped() || dialogue.thread_intent || !ledger.claim_thread(dialogue.id)) {
		throw std::runtime_error("スレッド作成結果が不明です。同じ受付IDのスレッドを確認してください。");
	}
	try {
		const auto name = lapilli::text::js_slice(dialogue.text("sprintName"), 0, 65) + " " + marker;
		const auto id = rest.create_thread(forum_id, name, sprint_card(dialogue, deps_.origin));
		ledger.save_thread(dialogue.id, rest.guild_id(), id);
		return {id, name, false};
	} catch (const teams::DiscordError& error) {
		if (is_definite_rejection(error)) ledger.thread_rejected(dialogue.id);
		throw;
	}
}

void Delivery::deliver_card(const Dialogue& dialogue) {
	const auto& rest = *deps_.forum;
	const auto forum_id = ensure_forum();
	if (deps_.stopped()) return;
	const auto thread = ensure_thread(forum_id, dialogue);
	if (thread.archived) rest.open(thread.id);
	if (deps_.stopped()) return;
	const auto card_id = dialogue.card_id.value_or(thread.id);
	if (!is_own_post(rest.message(thread.id, card_id), bot_id_)) throw std::runtime_error("保存済み確認カードを取得できません。");
	rest.edit(thread.id, card_id, sprint_card(dialogue, deps_.origin));
	deps_.ledger->save_card(dialogue.id, dialogue.revision(), card_id);
}

std::string Delivery::known_thread(const Dialogue& dialogue) {
	const auto& rest = *deps_.forum;
	if (!dialogue.thread_id) throw std::runtime_error("スプリントスレッドが未配達です。");
	const auto thread = rest.thread(*dialogue.thread_id, deps_.ledger->surface(rest.guild_id()).forum_id.value_or(""));
	if (!thread) throw std::runtime_error("スプリントスレッドを確認できません。");
	if (thread->archived) rest.open(thread->id);
	return thread->id;
}

void Delivery::post_once(const Dialogue& dialogue, Outbox box, const std::string& id, const std::string& marker, const std::function<std::string()>& make_text) {
	auto& ledger = *deps_.ledger;
	if (!ledger.delivery_ready(dialogue.id)) return;
	try {
		const auto& rest = *deps_.forum;
		const auto thread_id = known_thread(dialogue);
		const auto text = make_text();
		if (!rest.has_post(thread_id, bot_id_, "\n\n" + marker)) {
			if (deps_.stopped()) return;
			if (!ledger.claim(box, id)) throw std::runtime_error("配達結果が不明です。受付IDの投稿を照合してから復旧してください。");
			const Json message{{"content", lapilli::text::js_slice(text, 0, kMaxText) + "\n\n" + marker}, {"allowed_mentions", Json{{"parse", Json::array()}}},
				{"nonce", nonce_of(marker)}, {"enforce_nonce", true}};
			try {
				rest.send(thread_id, message, static_cast<long long>(lapilli::text::js_length(text)) > kMaxText ? std::optional(text) : std::nullopt);
			} catch (const teams::DiscordError& error) {
				if (is_definite_rejection(error)) ledger.rejected(box, id);
				throw;
			}
		}
		ledger.delivered(box, id);
	} catch (const std::exception& error) {
		record_failure(dialogue.id, error);
	}
}

void Delivery::run() {
	auto& ledger = *deps_.ledger;
	const auto cards = ledger.pending();
	const auto notices = ledger.notices();
	const auto results = ledger.results();
	if (cards.empty() && notices.empty() && results.empty()) return;
	if (bot_id_.empty()) bot_id_ = deps_.forum->bot_user_id();
	for (const auto& dialogue : cards) {
		if (deps_.stopped()) return;
		try {
			deliver_card(dialogue);
		} catch (const std::exception& error) {
			record_failure(dialogue.id, error);
		}
	}
	//カードを届けた後の様子で送る
	for (const auto& notice : notices) {
		if (deps_.stopped()) return;
		if (const auto dialogue = ledger.by_id(notice.dialogue_id)) {
			post_once(*dialogue, Outbox::notices, notice.id, "sprint-phase:" + notice.id, [&] { return phase_notice_text(notice.projection, deps_.origin); });
		}
	}
	for (const auto& record : results) {
		if (deps_.stopped()) return;
		if (const auto dialogue = ledger.find(record.event.at("dialogueKey").get<std::string>())) {
			const auto id = record.event.at("eventId").get<std::string>();
			post_once(*dialogue, Outbox::events, id, "sprint-result:" + id, [&] { return result_text(record); });
		}
	}
}

void Delivery::deliver() {
	try {
		run();
	} catch (const std::exception& error) {
		if (!deps_.stopped()) deps_.log(std::string("sprint dialogue delivery failed: ") + error.what());
	}
}

} // namespace concordia::sprints
