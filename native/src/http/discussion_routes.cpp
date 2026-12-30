// Domain: http-interface
#include "http/discussion_routes.hpp"

#include "http/admin_guard.hpp"

#include <algorithm>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

//チームと投稿の ID。この口でなければ nullopt
std::optional<std::pair<std::string, std::string>> target_of(const ServerRequest& request) {
	const auto rest = path_below(request.path, "/v1/teams");
	if (!rest || !is_read(request)) return std::nullopt;
	const auto parts = path_segments(*rest);
	if (parts.size() != 5 || parts[1] != "discussion" || parts[2] != "messages" || parts[4] != "attachments") return std::nullopt;
	return std::pair{parts[0], parts[3]};
}

bool is_team_id(const std::string& text) {
	return !text.empty() && text.size() <= 64 && std::all_of(text.begin(), text.end(), [](char c) {
		return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-';
	});
}
bool is_message_id(const std::string& text) { return text.size() >= 15 && text.size() <= 25 && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; }); }

} // namespace

bool discussion_routes_need_lane(const ServerRequest& request) { return target_of(request).has_value(); }

std::optional<ServerResponse> handle_discussion(const DiscussionRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto target = target_of(request);
	if (!target) return std::nullopt;
	const auto& [team_id, message_id] = *target;
	if (auto rejected = admin_rejection(request, context)) return rejected;
	if (!is_team_id(team_id) || !is_message_id(message_id)) return error_response(400, "invalid_id");
	if (!deps.store) return error_response(503, "team_discussion_unavailable");
	const auto row = deps.store->recorded_post(team_id, message_id);
	if (!row) return error_response(404, "not_found");
	const auto channel_id = row->at("channel_id").get<std::string>();
	Json view{{"ref", "discord:" + channel_id + "/" + message_id}, {"channel_id", channel_id}, {"message_id", message_id}, {"attachments", Json::array()}};
	const auto recorded = lapilli::json::try_parse(row->at("attachments_json").get<std::string>());
	if (!recorded || !recorded->is_array() || recorded->empty()) return json_response(200, view);
	if (!deps.attachments) return error_response(503, "discord_read_unavailable");
	const auto stored = discussion::store_attachments(*deps.attachments, team_id, channel_id, message_id);
	if (stored.error == "store_failed") return json_response(502, Json{{"error", stored.error}, {"detail", stored.detail}});
	if (!stored.error.empty()) return error_response(502, stored.error);
	view["attachments"] = stored.attachments;
	return json_response(200, view);
}

} // namespace concordia::http
