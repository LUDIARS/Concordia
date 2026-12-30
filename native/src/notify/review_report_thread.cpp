// Domain: chat-platforms
// 審査レポートをスレッドへ届ける Discord 側 (P7j)。説明は review_report_thread.hpp。
#include "notify/review_report_thread.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/json.hpp>

#include <memory>
#include <mutex>
#include <stdexcept>

namespace concordia::notify {

namespace {

using lapilli::Json;

constexpr std::string_view kLegacyReceiptPrefix = "Revisor report • ";

bool is_hex64(std::string_view text) {
	if (text.size() != 64) return false;
	for (const char c : text) {
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
	}
	return true;
}

std::optional<std::string> legacy_receipt_key(const ReportThreadMessage& message) {
	for (const auto& footer : message.footers) {
		if (!footer.starts_with(kLegacyReceiptPrefix)) continue;
		const auto key = footer.substr(kLegacyReceiptPrefix.size());
		if (is_hex64(key)) return key;
	}
	return std::nullopt;
}

ThreadReportPost report_post_of(const ReportThreadMessage& message, const ReportThreadPort& port) {
	ThreadReportPost post;
	post.id = message.id;
	post.created_at_ms = message.created_at_ms;
	post.content = message.content;
	for (const auto& attachment : message.attachments) {
		post.attachments.push_back(ThreadReportAttachment{attachment.name, attachment.size, [&port, url = attachment.url] { return port.read_attachment(url); }});
	}
	post.legacy_receipt_key = legacy_receipt_key(message);
	return post;
}

//この Bot の投稿だけ (人の投稿で受領を偽れない)
std::vector<ThreadReportPost> read_bot_posts(const ReportThreadPort& port, std::int64_t not_before_ms) {
	const auto bot = port.bot_id();
	if (!bot) throw std::runtime_error("Discord review reporter is not authenticated");
	std::vector<ThreadReportPost> posts;
	std::optional<std::string> before;
	while (true) {
		const auto page = port.fetch_page(before);
		if (page.empty()) break;
		for (const auto& message : page) {
			if (message.author_id == *bot && message.created_at_ms >= not_before_ms) posts.push_back(report_post_of(message, port));
		}
		const auto& oldest = page.back();
		if (before && oldest.id == *before) throw std::runtime_error("Discord report history did not advance");
		before = oldest.id;
		if (page.size() < kReportHistoryPageSize || oldest.created_at_ms < not_before_ms) break;
	}
	return posts;
}

std::string string_field(const Json& value, const char* key) {
	const auto found = value.find(key);
	return found != value.end() && found->is_string() ? found->get<std::string>() : std::string();
}

ReportThreadMessage message_of(const Json& value) {
	ReportThreadMessage message;
	message.id = string_field(value, "id");
	message.created_at_ms = shared::parse_iso_ms(string_field(value, "timestamp")).value_or(0);
	message.content = string_field(value, "content");
	if (const auto author = value.find("author"); author != value.end() && author->is_object()) message.author_id = string_field(*author, "id");
	if (const auto attachments = value.find("attachments"); attachments != value.end() && attachments->is_array()) {
		for (const auto& item : *attachments) {
			if (!item.is_object()) continue;
			const auto size = item.find("size");
			message.attachments.push_back(ReportThreadAttachment{string_field(item, "filename"),
				size != item.end() && size->is_number_integer() ? size->get<std::int64_t>() : -1, string_field(item, "url")});
		}
	}
	if (const auto embeds = value.find("embeds"); embeds != value.end() && embeds->is_array()) {
		for (const auto& embed : *embeds) {
			if (!embed.is_object()) continue;
			const auto footer = embed.find("footer");
			if (footer != embed.end() && footer->is_object()) message.footers.push_back(string_field(*footer, "text"));
		}
	}
	return message;
}

} // namespace

ReportThreadPort rest_report_thread_port(const DiscordRest& rest, const std::string& thread_id) {
	if (!is_snowflake(thread_id)) throw std::runtime_error("Test surface thread id is not a Discord id");
	ReportThreadPort port;
	auto cached = std::make_shared<std::optional<std::string>>();
	port.bot_id = [&rest, cached] {
		if (!*cached) *cached = rest.current_user_id();
		return *cached;
	};
	port.fetch_page = [&rest, thread_id](const std::optional<std::string>& before) {
		std::string path = "/channels/" + thread_id + "/messages?limit=" + std::to_string(kReportHistoryPageSize);
		if (before) {
			if (!is_snowflake(*before)) throw std::runtime_error("Discord report history returned an invalid message id");
			path += "&before=" + *before;
		}
		const auto result = rest.call("GET", path, std::nullopt);
		if (!result.ok || !result.body || !result.body->is_array()) throw std::runtime_error("Discord report history could not be read: " + result.error);
		std::vector<ReportThreadMessage> page;
		for (const auto& item : *result.body) {
			if (item.is_object()) page.push_back(message_of(item));
		}
		return page;
	};
	port.read_attachment = [&rest](const std::string& url) { return rest.read_attachment(url); };
	port.send = [&rest, thread_id](const ReviewReportMessage& message, const std::string& nonce) {
		Json payload = Json::object();
		payload["content"] = message.content;
		payload["allowed_mentions"] = Json{{"parse", Json::array()}};
		payload["nonce"] = nonce;
		payload["enforce_nonce"] = true;
		DiscordCallResult result;
		if (message.attachment) {
			payload["attachments"] = Json::array({Json{{"id", 0}, {"filename", message.attachment->name}}});
			result = rest.call_multipart("POST", "/channels/" + thread_id + "/messages", payload,
				{lapilli::http::FormPart{"files[0]", message.attachment->name, "text/plain; charset=utf-8", message.attachment->text}});
		} else {
			result = rest.call("POST", "/channels/" + thread_id + "/messages", payload);
		}
		if (!result.ok || !result.body || !result.body->is_object()) throw std::runtime_error("Discord review report could not be sent: " + result.error);
		const auto id = string_field(*result.body, "id");
		if (id.empty()) throw std::runtime_error("Discord review report send returned no message id");
		return id;
	};
	return port;
}

void post_review_documents(const ReportThreadPort& port, const ThreadReceiptLedger& ledger, const std::vector<ReviewDocument>& documents,
	const std::function<std::int64_t()>& now_ms) {
	ReviewReportDelivery delivery;
	delivery.read_receipts = [&port, &ledger](const std::vector<ReviewReportMessage>& messages) {
		const auto recorded = ledger.list();
		const bool imported = ledger.legacy_imported();
		const auto window = receipt_history_window(recorded, imported);
		std::optional<std::vector<ThreadReportPost>> history;
		if (window) history = read_bot_posts(port, *window);
		return settle_receipts(messages, recorded, imported, history, ledger);
	};
	delivery.send = [&port, &ledger, &now_ms](const ReviewReportMessage& message) {
		ledger.mark_pending(message.key, now_ms());
		//受け付けた送信の応答を失ったすぐの送り直しは、Discord も nonce で束ねる
		const auto id = port.send(message, message.key.substr(0, 24));
		ledger.mark_delivered(message.key, id);
	};
	deliver_review_documents(documents, delivery);
}

} // namespace concordia::notify
