// Domain: daily-goal-run
// @spec デイリーゴール (WM-2) / Memoria との契約
#include "daily_goals/journal.hpp"

#include "org/store.hpp"

#include <lapilli/url.hpp>

namespace concordia::daily_goals {

namespace {

using lapilli::json::Json;

constexpr std::chrono::milliseconds kTimeout{15'000};

struct Answer {
	int status = 0;	//届かなければ 0
	std::string error;
	Json body;

	[[nodiscard]] bool ok() const { return status >= 200 && status < 300; }
	[[nodiscard]] JournalResult failure() const {
		JournalResult out;
		out.kind = status == 0 || status >= 500 ? JournalResult::Kind::unknown : JournalResult::Kind::rejected;
		out.error = status == 0 ? error : "memoria responded " + std::to_string(status);
		return out;
	}
};

struct Client {
	std::string base;
	JournalFetch fetch;

	[[nodiscard]] Answer call(const std::string& method, const std::string& path, const std::optional<Json>& body) const {
		lapilli::http::ClientRequest request;
		request.method = method;
		request.url = base + path;
		request.timeout = kTimeout;
		if (body) {
			request.headers = {{"content-type", "application/json"}};
			request.body = lapilli::json::stringify(*body);
		}
		try {
			const auto response = fetch(request);
			return {response.status, "", lapilli::json::try_parse(response.body).value_or(Json(nullptr))};
		} catch (const lapilli::http::FetchError& error) {
			return {0, std::string("memoria request failed: ") + lapilli::http::kind_name(error.kind()), nullptr};
		}
	}
};

std::optional<std::string> url_of(const Json& body) {
	auto url = org::text_of(body, "url");
	return url && !url->empty() ? url : std::nullopt;
}

std::string diary_path(const std::string& date) { return "/api/diary/" + lapilli::url::encode_uri_component(date) + "/sections/" + kJournalSource; }

//番号の ID も文字列にする
std::string id_of(const Json& note) {
	const auto it = note.find("id");
	if (it == note.end()) return "";
	return it->is_string() ? it->get<std::string>() : it->is_number() ? lapilli::json::stringify(*it) : "";
}

} // namespace

Journal memoria_journal(std::string base_url, JournalFetch fetch) {
	while (base_url.ends_with('/')) base_url.pop_back();
	const Client client{std::move(base_url), std::move(fetch)};
	Journal out;
	out.put_diary = [client](const std::string& date, const std::string& title, const std::string& markdown) {
		const auto answer = client.call("PUT", diary_path(date), Json{{"title", title}, {"markdown", markdown}});
		if (!answer.ok()) return answer.failure();
		JournalResult result;
		result.url = url_of(answer.body);
		return result;
	};
	out.check_diary = [client](const std::string& date) {
		const auto answer = client.call("GET", diary_path(date), std::nullopt);
		JournalResult result;
		if (answer.status == 404) return result;
		if (!answer.ok()) return answer.failure();
		result.exists = true;
		result.url = url_of(answer.body);
		return result;
	};
	out.create_note = [client](const std::string& date, const std::string& title, const std::string& markdown) {
		const auto answer = client.call("POST", "/api/notes/from-text",
			Json{{"external_id", std::string(kJournalSource) + ":" + date}, {"source", kJournalSource}, {"title", title}, {"markdown", markdown}});
		if (!answer.ok()) return answer.failure();
		const auto wrapped = answer.body.find("note");
		const auto& note = wrapped != answer.body.end() && wrapped->is_object() ? *wrapped : answer.body;
		JournalResult result;
		result.note_id = id_of(note);
		if (result.note_id->empty()) return JournalResult{JournalResult::Kind::unknown, "memoria returned no note id", false, std::nullopt, std::nullopt};
		result.url = url_of(note);
		if (!result.url) result.url = url_of(answer.body);
		return result;
	};
	return out;
}

} // namespace concordia::daily_goals
