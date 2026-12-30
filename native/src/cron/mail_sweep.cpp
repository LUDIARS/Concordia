// Domain: parttimer-review-scheduling
// Quaestor のメールの取り込みを 1 回頼み、渡してよい欄だけにする (TS 版 agent-job-sources/quaestor-mail-http.ts・agent-jobs/quaestor-mail-*-data.ts の写し)。
// 本文・件名・差出人・宛先・内部の URL は出さない。取り込みの頼みは送り直さない (届いたか分からないときは「不明」)。
#include "cron/sources.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <cmath>
#include <set>

namespace concordia::cron {

namespace {

constexpr std::string_view kClasses[] = {"invoice", "cloud_notice", "ci_failure", "dependabot", "ignore"};
constexpr std::string_view kErrors[] = {"auth", "rate_limit", "not_found", "network", "invalid_response"};

//0 以上の整数なら、その値。違えば null
Json count(const Json& row, const char* key) {
	if (!row.is_object() || !row.contains(key) || !row.at(key).is_number()) return nullptr;
	const auto value = lapilli::json::js_number_value(row.at(key));
	if (!(value >= 0) || value > 9007199254740991.0 || std::floor(value) != value) return nullptr;
	return static_cast<std::int64_t>(value);
}
bool hex_id(std::string_view text) {
	return text == "*" || (!text.empty() && text.size() <= 32 && text.find_first_not_of("0123456789abcdefABCDEF") == std::string_view::npos);
}
bool uuid(std::string_view text) {
	if (text.size() != 36) return false;
	for (std::size_t i = 0; i < text.size(); ++i) {
		const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
		if (dash ? text[i] != '-' : std::string_view("0123456789abcdefABCDEF").find(text[i]) == std::string_view::npos) return false;
	}
	return true;
}
Json token(const Json& row, const char* key) {
	if (!row.contains(key) || !row.at(key).is_string()) return nullptr;
	const auto text = row.at(key).get<std::string>();
	const bool plain = !text.empty() && text.size() <= 64 && text.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string::npos;
	return plain ? Json(text) : Json(nullptr);
}
Json iso_time(const Json& row, const char* key) {
	const auto ms = count(row, key);
	return ms.is_null() || ms.get<std::int64_t>() > 8'640'000'000'000'000 ? Json(nullptr) : Json(shared::format_iso_ms(ms.get<std::int64_t>()));
}

struct Reply {
	int status = 0;	//0 は届かなかった
	Json body;
	bool timeout = false;
};
Reply send(const MailFetch& fetch, const std::string& method, const std::string& url, std::int64_t timeout_ms) {
	lapilli::http::ClientRequest request;
	request.method = method;
	request.url = url;
	request.redirect = lapilli::http::RedirectMode::error;
	request.timeout = std::chrono::milliseconds(timeout_ms);
	if (method == "POST") {
		request.headers.emplace_back("content-type", "application/json");
		request.body = "{}";
	}
	try {
		const auto response = fetch(request);
		return {response.status, lapilli::json::try_parse(response.body).value_or(Json(nullptr)), false};
	} catch (const lapilli::http::FetchError& error) {
		return {0, nullptr, error.kind() == lapilli::http::FetchErrorKind::timeout};
	} catch (const std::exception&) {
		return {};
	}
}
bool ok(const Reply& reply) { return reply.status >= 200 && reply.status < 300; }

//要確認の文書の ID。読めなければ「取れなかった」と印を付ける
Json with_review_ids(Json data, const std::string& url, const MailFetch& fetch) {
	const auto reply = send(fetch, "GET", url + "/documents?status=needs_review", 5000);
	const bool read = ok(reply) && reply.body.is_array();
	Json ids = Json::array();
	std::set<std::string> seen;
	if (read) {
		for (const auto& item : reply.body) {
			if (!item.is_object() || !item.contains("id") || !item.at("id").is_string()) continue;
			const auto id = item.at("id").get<std::string>();
			if (uuid(id) && seen.insert(id).second) ids.push_back(id);
		}
	}
	data["needs_review_ids"] = ids;
	if (!read) data["needs_review_ids_unavailable"] = true;
	return data;
}
Json failure(const char* status, const char* kind) { return Json{{"sweep_status", status}, {"failure_kind", kind}}; }

} // namespace

Json project_mail_sweep(const Json& payload) {
	if (!payload.is_object() || !payload.contains("processed") || !payload.at("processed").is_object() || !payload.contains("errors") || !payload.at("errors").is_array()) return nullptr;
	if (payload.contains("disabled") && !payload.at("disabled").is_boolean()) return nullptr;
	Json processed = Json::object();
	for (const auto key : kClasses) {
		processed[std::string(key)] = count(payload.at("processed"), std::string(key).c_str());
		if (processed.at(std::string(key)).is_null()) return nullptr;
	}
	Json out{{"fetched", count(payload, "fetched")}, {"processed", processed}, {"committed", count(payload, "committed")}, {"needs_review", count(payload, "needs_review")}, {"notified", count(payload, "notified")}};
	for (const char* key : {"fetched", "committed", "needs_review", "notified"}) {
		if (out.at(key).is_null()) return nullptr;
	}
	out["disabled"] = payload.contains("disabled") && payload.at("disabled") == Json(true);
	out["errors"] = Json::array();
	for (const auto& item : payload.at("errors")) {
		const auto text = [&](const char* key) { return item.is_object() && item.contains(key) && item.at(key).is_string() ? item.at(key).get<std::string>() : std::string(); };
		auto kind = text("error");
		if (kind.starts_with("mail_")) kind = kind.substr(5);
		const bool known = std::find(std::begin(kErrors), std::end(kErrors), kind) != std::end(kErrors);
		out["errors"].push_back(Json{{"message_id", hex_id(text("message_id")) ? text("message_id") : "*"}, {"kind", known ? kind : "processing_error"}});
	}
	return out;
}

Json project_mail_crawler(const Json& payload) {
	const auto flag = [&](const char* key) { return payload.is_object() && payload.contains(key) && payload.at(key).is_boolean(); };
	if (!flag("ready") || !flag("running")) return nullptr;
	const auto part = [&](const char* key) { return payload.contains(key) && payload.at(key).is_object() ? payload.at(key) : Json(nullptr); };
	const auto failed = part("lastFailure");
	const auto backfill = part("backfill");
	Json out{{"ready", payload.at("ready")}, {"running", payload.at("running")}, {"pending", count(payload, "pending")}, {"processed", count(payload, "processed")}, {"failures", count(payload, "failures")},
		{"next_at", iso_time(payload, "nextAt")}, {"last_failure", nullptr}, {"backfill", nullptr}};
	if (!failed.is_null()) out["last_failure"] = Json{{"stage", token(failed, "stage")}, {"category", token(failed, "category")}, {"http_status", count(failed, "status")}, {"at", iso_time(failed, "at")}};
	if (!backfill.is_null()) out["backfill"] = Json{{"status", token(backfill, "status")}, {"processed", count(backfill, "processed")}};
	return out;
}

Json sweep_mail(const std::function<std::optional<int>()>& port, const MailFetch& fetch) {
	std::optional<int> found;
	try {
		found = port();
	} catch (const std::exception&) {
		found.reset();
	}
	if (!found) return failure("failed", "endpoint_unavailable");
	const auto url = "http://127.0.0.1:" + std::to_string(*found) + "/v1/mail";
	const auto reply = send(fetch, "POST", url + "/sweep", 90'000);
	if (reply.status == 0) return failure("unknown", reply.timeout ? "timeout" : "transport");
	if (reply.status == 409) {
		const bool owned = reply.body.is_object() && reply.body.contains("error") && reply.body.at("error").is_string() && reply.body.at("error").get<std::string>().starts_with("crawler owns ingestion");
		if (!owned) {
			auto out = failure("failed", "http_error");
			out["http_status"] = 409;
			return out;
		}
		//常駐の巡回が取り込みを持っている。巡回の様子を渡す
		const auto state = send(fetch, "GET", url + "/crawler", 5000);
		const auto crawler = ok(state) ? project_mail_crawler(state.body) : Json(nullptr);
		if (crawler.is_null()) return failure("failed", "crawler_unavailable");
		return with_review_ids(Json{{"sweep_status", "crawler"}, {"crawler", crawler}}, url, fetch);
	}
	if (!ok(reply)) {
		auto out = failure(reply.status >= 500 ? "unknown" : "failed", "http_error");
		out["http_status"] = reply.status;
		return out;
	}
	auto sweep = project_mail_sweep(reply.body);
	if (sweep.is_null()) return failure("unknown", "invalid_response");
	const bool disabled = sweep.at("disabled") == Json(true);
	sweep["sweep_status"] = disabled ? "disabled" : "completed";
	if (disabled || sweep.at("needs_review") == Json(0)) {
		sweep["needs_review_ids"] = Json::array();
		return sweep;
	}
	return with_review_ids(std::move(sweep), url, fetch);
}

} // namespace concordia::cron
