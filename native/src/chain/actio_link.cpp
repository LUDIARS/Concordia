// Domain: service-chain
#include "chain/actio_link.hpp"

#include "chain/json_bridge.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <string_view>
#include <utility>

namespace concordia::chain {

using lapilli::Json;
using lapilli::http::FetchError;
using lapilli::http::FetchErrorKind;

namespace {

constexpr std::uint16_t kTaskList = 0x0b10;
constexpr std::uint16_t kTooLarge = 0x0b07;
constexpr std::string_view kTasks = "/api/tasks";

struct Read {
	std::string_view path;
	std::uint16_t operation;
};
constexpr std::array<Read, 4> kReads{{
	{"/api/auth/me", 0x0b01},
	{"/api/teams", 0x0b02},
	{"/api/projects/cc", 0x0b03},
	{"/api/tasks/categories", 0x0b18},
}};

//error フレームの番号 → HTTP の口の status
int status_of(const celeritas::Refused& refused) {
	switch (refused.code) {
	case 0x0b01:
	case 0x0b03: return 400;
	case kActioPeer.unauthenticated: return 401;
	case 0x0b04: return 403;
	case 0x0b05: return 404;
	case 0x0b06: return 409;
	case kTooLarge: return 413;
	default: return refused.retryable ? 503 : 500;	//混んでいる、データベースが使えない、中の失敗
	}
}

int whole_number(const Json& params, const char* name) {
	const auto found = params.find(name);
	if (found == params.end()) return 0;
	const auto& text = found->get_ref<const std::string&>();
	int value = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	return error == std::errc() && end == text.data() + text.size() ? value : 0;
}

} // namespace

std::optional<ActioCall> actio_call(const std::string& method, const std::string& path, const std::optional<Json>& body) {
	const auto mark = path.find('?');
	const auto place = std::string_view(path).substr(0, mark);
	Json params = Json::object();
	if (mark != std::string::npos) {
		//問い合わせの項目は、一覧だけが同じ名前で受ける
		if (method != "GET" || place != kTasks) return std::nullopt;
		for (auto& [name, value] : lapilli::url::parse_query(path.substr(mark + 1))) {
			if (params.contains(name)) return std::nullopt;
			params[name] = std::move(value);
		}
	}
	if (method == "GET") {
		if (const auto* const read = std::ranges::find(kReads, place, &Read::path); read != kReads.end()) return ActioCall{read->operation, std::move(params)};
		if (place == kTasks) {
			const int page = whole_number(params, "limit");
			return ActioCall{kTaskList, std::move(params), page};
		}
	}
	if (method == "POST" && place == kTasks && body && body->is_object()) return ActioCall{0x0b12, Json{{"task", *body}}};
	//残りは /api/tasks/<id>
	if (!place.starts_with(kTasks) || place.size() <= kTasks.size() + 1 || place[kTasks.size()] != '/') return std::nullopt;
	const auto rest = place.substr(kTasks.size() + 1);
	const auto id = rest.contains('/') ? std::nullopt : lapilli::url::decode_uri_component(rest);
	if (!id || id->empty()) return std::nullopt;
	if (method == "GET") return ActioCall{0x0b11, Json{{"id", *id}}};
	if (method == "PATCH" && body && body->is_object()) return ActioCall{0x0b13, Json{{"id", *id}, {"changes", *body}}};
	return std::nullopt;
}

std::optional<actio::LinkReply> ActioLink::call(const std::string& method, const std::string& path, const std::optional<Json>& body, std::chrono::milliseconds timeout) {
	auto asked = actio_call(method, path, body);
	if (!asked || !SingleCaller::carries(asked->params)) return std::nullopt;
	const auto until = std::chrono::steady_clock::now() + timeout;
	while (true) {
		const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now());
		if (left.count() <= 0) throw FetchError(FetchErrorKind::timeout, "actio did not answer in time");
		const auto answer = caller_.call(asked->operation, asked->params, left);
		if (answer.body) return actio::LinkReply{200, from_portus(*answer.body)};
		if (!answer.refused) {
			if (std::chrono::steady_clock::now() >= until) throw FetchError(FetchErrorKind::timeout, "actio did not answer in time");
			throw FetchError(FetchErrorKind::connect, "actio: " + std::string(celeritas::to_string(answer.lost)));
		}
		if (answer.refused->code == kTooLarge) {
			//1 回の答えは 1 MiB まで。一覧は件数を減らして同じ所から読む (続きは nextCursor で読まれる)
			if (asked->page > 1) {
				asked->page = std::max(1, asked->page / 4);
				asked->params["limit"] = std::to_string(asked->page);
				continue;
			}
			//書き込みは済んでいて、答えだけが大きすぎることがある
			if (method != "GET") throw FetchError(FetchErrorKind::too_large, "actio: the answer is too large");
		}
		return actio::LinkReply{status_of(*answer.refused), nullptr};
	}
}

} // namespace concordia::chain
