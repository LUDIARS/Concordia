// Domain: knowledge-flow
#include "knowledge/delivery.hpp"

#include "slack/text.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <stdexcept>

namespace concordia::knowledge {

namespace {

constexpr std::int64_t kRetrySec = 60;

std::string text_at(const Json& row, const char* key) { return org::text_of(row, key).value_or(""); }

const char* state_of(Sent sent) {
	switch (sent) {
		case Sent::sent: return "sent";
		case Sent::later: return "pending";
		case Sent::failed: return "failed";
		case Sent::unknown: break;
	}
	return "unknown";
}

bool refused(int status) { return status >= 400 && status < 500 && status != 429; }
//投稿の前の読み取りとスレッドの用意。まだ何も送っていないので、断られた物以外はやり直してよい
Sent before_sending(const notify::DiscordCallResult& result) { return refused(result.status) ? Sent::failed : Sent::later; }

bool is_thread(const Json& channel) {
	const auto type = channel.value("type", -1);
	return type == 10 || type == 11 || type == 12;
}

} // namespace

bool deliver_one(org::Store& store, std::int64_t now_sec, const std::optional<std::string>& discord_guild, const std::function<Sent(const Notice&)>& send) {
	const auto notice = store.write([&](org::Tx& tx) -> std::optional<Notice> {
		//id の列は store が数として読むので、文字列の id は別の名前で出す
		const auto row = tx.first(std::string("SELECT id AS notice_id,channel,thread,text FROM knowledge_flow_notifications WHERE state='pending' AND retry_after<=? AND channel ") + (discord_guild ? "LIKE" : "NOT LIKE") + " ? ORDER BY rowid LIMIT 1",
			{now_sec, discord_guild ? "discord:" + *discord_guild + ":%" : std::string("discord:%")});
		if (!row) return std::nullopt;
		tx.exec("UPDATE knowledge_flow_notifications SET state='sending' WHERE id=?", {row->at("notice_id")});
		return Notice{text_at(*row, "notice_id"), text_at(*row, "channel"), text_at(*row, "thread"), text_at(*row, "text")};
	});
	if (!notice) return false;
	auto sent = Sent::unknown;
	try {
		sent = send(*notice);
	} catch (const std::exception&) {
		//届いたかどうか分からない
	}
	store.write([&](org::Tx& tx) {
		if (sent == Sent::sent) return tx.exec("UPDATE knowledge_flow_notifications SET state='sent' WHERE id=?", {notice->id});
		return tx.exec("UPDATE knowledge_flow_notifications SET state=?,retry_after=? WHERE id=?", {state_of(sent), now_sec + kRetrySec, notice->id});
	});
	return true;
}

Sent send_to_discord(const notify::DiscordRest& rest, const std::string& guild_id, const Notice& notice, const std::vector<Material>& materials) {
	const auto parts = lapilli::text::split(notice.thread, ':');
	const bool post = parts.size() == 3 && parts[0] == "post";
	if (!post && !(parts.size() == 2 && parts[0] == "thread")) return Sent::failed;
	const auto& channel_id = parts[1];
	const auto find = [&](const std::string& id) { return rest.call("GET", "/channels/" + id, std::nullopt); };
	const auto source = find(channel_id);
	if (!source.ok || !source.body) return before_sending(source);
	if (text_at(*source.body, "guild_id") != guild_id || (!post && !is_thread(*source.body))) return Sent::failed;
	std::string destination = channel_id;
	if (post) {
		//投稿から作ったスレッドの ID は、元の投稿の ID と同じ
		const auto& message_id = parts[2];
		auto thread = find(message_id);
		if (!thread.ok && thread.status == 404) thread = rest.call("POST", "/channels/" + channel_id + "/messages/" + message_id + "/threads", Json{{"name", "記事レビュー " + message_id}});
		if (!thread.ok || !thread.body) return before_sending(thread);
		if (!is_thread(*thread.body) || text_at(*thread.body, "parent_id") != channel_id) return Sent::failed;
		destination = message_id;
	}
	Json body{{"content", notice.text}, {"allowed_mentions", Json{{"parse", Json::array()}}}};
	const auto path = "/channels/" + destination + "/messages";
	notify::DiscordCallResult sent;
	if (materials.empty()) {
		sent = rest.call("POST", path, body);
	} else {
		std::vector<lapilli::http::FormPart> files;
		body["attachments"] = Json::array();
		for (std::size_t i = 0; i < materials.size(); ++i) {
			body["attachments"].push_back(Json{{"id", i}, {"filename", materials[i].name}});
			files.push_back({"files[" + std::to_string(i) + "]", materials[i].name, "text/markdown; charset=utf-8", materials[i].markdown});
		}
		sent = rest.call_multipart("POST", path, body, std::move(files));
	}
	if (sent.ok) return Sent::sent;
	return sent.status == 429 ? Sent::later : refused(sent.status) ? Sent::failed : Sent::unknown;
}

Sent send_to_slack(const slack::SlackWebApi& api, const Notice& notice) {
	const auto sent = api.call("chat.postMessage", Json{{"channel", notice.channel}, {"thread_ts", notice.thread}, {"text", slack::neutralize(notice.text)}, {"mrkdwn", false}, {"unfurl_links", false}, {"unfurl_media", false}});
	if (sent.ok) return Sent::sent;
	for (const std::string_view code : {"channel_not_found", "not_in_channel", "missing_scope", "is_archived"}) {
		if (sent.code == code) return Sent::failed;
	}
	return !sent.code.empty() || sent.status == 429 ? Sent::later : Sent::unknown;
}

void publish_one(org::Store& store, std::int64_t now_sec, const std::string& base, const Fetch& fetch) {
	const auto row = store.write([&](org::Tx& tx) {
		auto found = tx.first("SELECT p.article_id,p.publication_key,j.page,d.markdown FROM knowledge_flow_memoria_publications p JOIN knowledge_flow_jobs j ON j.article_id=p.article_id "
							  "JOIN knowledge_flow_documents d ON d.article_id=p.article_id AND d.kind='knowledge' WHERE p.remote_id IS NULL AND p.next_attempt<=? ORDER BY p.next_attempt,p.article_id LIMIT 1", {now_sec});
		if (found) tx.exec("UPDATE knowledge_flow_memoria_publications SET next_attempt=? WHERE article_id=?", {now_sec + kRetrySec, found->at("article_id")});
		return found;
	});
	if (!row) return;
	const auto url = lapilli::url::resolve("/api/ai/articles/imports/" + lapilli::url::encode_uri_component(text_at(*row, "publication_key")), lapilli::url::parse(base).value_or(lapilli::url::Url{}));
	if (!url || url->protocol != "http:" || (url->hostname != "localhost" && url->hostname != "127.0.0.1" && url->hostname != "[::1]")) throw std::runtime_error("Local Memoria URL required");
	const auto page = lapilli::json::parse(text_at(*row, "page"));
	lapilli::http::ClientRequest request;
	request.method = "PUT";
	request.url = url->href();
	request.headers = {{"content-type", "application/json"}};
	request.body = lapilli::json::stringify(Json{{"title", page.at("title")}, {"body_md", row->at("markdown")}, {"source_url", page.at("url")}});
	request.redirect = lapilli::http::RedirectMode::error;
	request.timeout = std::chrono::milliseconds(10'000);
	const auto response = fetch(request);
	if (!response.ok()) throw std::runtime_error("Memoria publication HTTP " + std::to_string(response.status));
	const auto result = lapilli::json::try_parse(response.body);
	const auto id = result && result->is_object() && result->contains("id") && result->at("id").is_number_integer() ? result->at("id").get<std::int64_t>() : 0;
	if (id < 1) throw std::runtime_error("Missing Memoria article ID");
	store.write([&](org::Tx& tx) { return tx.exec("UPDATE knowledge_flow_memoria_publications SET remote_id=? WHERE article_id=?", {id, row->at("article_id")}); });
}

} // namespace concordia::knowledge
