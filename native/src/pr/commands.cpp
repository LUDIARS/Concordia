// Domain: governance
// /prs・/rv-prs・/concordia prs の答えの文 (TS 版 discord/commands/prs.ts・rv-prs.ts・slack/slash.ts の写し)。説明は commands.hpp。
#include "pr/commands.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <exception>
#include <optional>
#include <variant>

namespace concordia::pr {

using lapilli::json::Json;

namespace {

struct CallError {
	std::string message;
};

//callConcordia と同じ読み方: 空の本文は {}、ok でなければ error / message / "HTTP <status>"
std::variant<Json, CallError> call(const LocalGet& get, const std::string& path, const std::string& query) {
	try {
		const auto response = get(path, query);
		Json json = Json::object();
		if (!response.body.empty()) {
			auto parsed = lapilli::json::try_parse(response.body);
			if (!parsed) return CallError{"invalid JSON from Concordia"};
			json = std::move(*parsed);
		}
		if (response.status < 200 || response.status >= 300) {
			if (json.is_object()) {
				if (const auto error = json.find("error"); error != json.end() && error->is_string()) return CallError{error->get<std::string>()};
				if (const auto message = json.find("message"); message != json.end() && message->is_string()) {
					return CallError{message->get<std::string>()};
				}
			}
			return CallError{"HTTP " + std::to_string(response.status)};
		}
		return json;
	} catch (const std::exception& failure) {
		return CallError{failure.what()};
	}
}

std::optional<std::string> markdown_of(const Json& json) {
	if (!json.is_object()) return std::nullopt;
	const auto found = json.find("markdown");
	if (found == json.end() || !found->is_string()) return std::nullopt;
	return found->get<std::string>();
}

} // namespace

std::string prs_command_reply(const LocalGet& get) {
	const auto result = call(get, "/v1/prs/digest", "");
	if (const auto* error = std::get_if<CallError>(&result)) return "pr queue failed: " + error->message;
	const auto markdown = markdown_of(std::get<Json>(result));
	return lapilli::text::js_slice(markdown.value_or("(empty)"), 0, static_cast<long long>(kCommandReplyLimit));
}

std::string rv_prs_command_reply(const LocalGet& get, const std::string& repository) {
	const auto trimmed = lapilli::text::js_trim(repository);
	const auto query = trimmed.empty() ? std::string() : "repository=" + lapilli::url::encode_uri_component(trimmed);
	const auto result = call(get, "/v1/prs/revisor/digest", query);
	if (std::holds_alternative<CallError>(result)) return std::string(kRvPrsFailed);
	const auto markdown = markdown_of(std::get<Json>(result));
	if (!markdown) return std::string(kRvPrsFailed);
	const auto shown = lapilli::text::js_slice(*markdown, 0, static_cast<long long>(kCommandReplyLimit));
	return shown.empty() ? std::string("(empty)") : shown;
}

std::string slack_prs_reply(const LocalGet& get) {
	try {
		const auto response = get("/v1/prs/digest", "");
		if (response.status < 200 || response.status >= 300) return "PR キュー取得失敗 (" + std::to_string(response.status) + ")";
		const auto json = lapilli::json::parse(response.body);
		const auto markdown = lapilli::text::js_trim(markdown_of(json).value_or(""));
		return markdown.empty() ? std::string("PR はありません。") : markdown;
	} catch (const std::exception& failure) {
		return std::string("エラー: ") + failure.what();
	}
}

} // namespace concordia::pr
