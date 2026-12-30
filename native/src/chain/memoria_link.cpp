// Domain: service-chain
#include "chain/memoria_link.hpp"

#include "chain/json_bridge.hpp"

#include <lapilli/url.hpp>
#include <portus/cbor.hpp>

#include <algorithm>
#include <chrono>
#include <utility>

namespace concordia::chain {

using lapilli::Json;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using lapilli::http::FetchError;
using lapilli::http::FetchErrorKind;

namespace {

constexpr std::uint16_t kSectionRead = 0x0e01;
constexpr std::uint16_t kSectionPut = 0x0e02;
constexpr std::uint16_t kNoteImport = 0x0e03;
constexpr std::uint16_t kArticleImport = 0x0e04;
constexpr std::string_view kDiary = "/api/diary/";
constexpr std::string_view kSections = "/sections/";
constexpr std::string_view kNote = "/api/notes/from-text";
constexpr std::string_view kArticle = "/api/ai/articles/imports/";

//error フレームの番号 → HTTP の口の status。4xx は断られた、5xx は分からない (呼ぶ側が後で送り直す)
int status_of(const celeritas::Refused& refused) {
	switch (refused.code) {
	case 0x0e01:
	case 0x0e04: return 400;
	case kMemoriaPeer.unauthenticated: return 401;
	case 0x0e03: return 403;
	case 0x0e07: return 404;
	default: return refused.retryable ? 503 : 500;	//混んでいる、中の失敗、Tabula が答えない
	}
}

//同じ宛先を同じ文にそろえる (大文字、既定の port)
std::string written(const std::string& text) {
	const auto url = lapilli::url::parse(text);
	return url ? url->href() : text;
}

//HTTP の口は、ノートの場所を要求の宛先を付けて返す。操作の答えは宛先を知らないので path だけになる
std::string body_of(Json answer, const std::string& base) {
	const auto url = answer.find("url");
	if (url != answer.end() && url->is_string() && url->get_ref<const std::string&>().starts_with('/')) *url = base + url->get<std::string>();
	return lapilli::json::stringify(answer);
}

std::optional<std::string> segment(std::string_view text) {
	if (text.empty() || text.contains('/')) return std::nullopt;
	return lapilli::url::decode_uri_component(text);
}

} // namespace

std::optional<MemoriaCall> memoria_call(std::string_view method, std::string_view path, const std::string& body) {
	if (path.contains('?') || path.contains('#')) return std::nullopt;
	MemoriaCall out{0, Json::object()};
	if (method != "GET") {
		auto given = lapilli::json::try_parse(body);
		if (!given || !given->is_object()) return std::nullopt;
		out.params = std::move(*given);
	}
	const auto add = [&out](const char* name, const std::optional<std::string>& value) {
		if (!value || value->empty() || out.params.contains(name)) return false;
		out.params[name] = *value;
		return true;
	};
	if (path.starts_with(kDiary)) {
		const auto rest = path.substr(kDiary.size());
		const auto mark = rest.find(kSections);
		if (mark == std::string_view::npos || !add("date", segment(rest.substr(0, mark))) || !add("source", segment(rest.substr(mark + kSections.size())))) return std::nullopt;
		if (method != "GET" && method != "PUT") return std::nullopt;
		out.operation = method == "GET" ? kSectionRead : kSectionPut;
	} else if (path == kNote && method == "POST") {
		out.operation = kNoteImport;
	} else if (path.starts_with(kArticle) && method == "PUT") {
		if (!add("key", segment(path.substr(kArticle.size())))) return std::nullopt;
		out.operation = kArticleImport;
	} else {
		return std::nullopt;
	}
	//どの項目も文字列だけを受ける
	if (!std::ranges::all_of(out.params, [](const Json& value) { return value.is_string(); })) return std::nullopt;
	return out;
}

HttpFetch memoria_fetch(SingleCaller caller, std::string base, HttpFetch http) {
	base = written(base);
	while (base.ends_with('/')) base.pop_back();
	return [caller = std::move(caller), base = std::move(base), http = std::move(http)](const ClientRequest& request) -> ClientResponse {
		const auto url = written(request.url);
		if (!url.starts_with(base + "/")) return http(request);
		const auto asked = memoria_call(request.method, std::string_view(url).substr(base.size()), request.body);
		if (!asked) return http(request);
		const auto encoded = portus::cbor_encode(to_portus(asked->params)).bytes;
		if (!encoded || encoded->size() > kLargestMemoriaRequest) return http(request);
		const auto until = std::chrono::steady_clock::now() + request.timeout;
		const auto answer = caller.call(asked->operation, asked->params, request.timeout);
		ClientResponse out;
		if (answer.body) {
			out.status = 200;
			out.body = body_of(from_portus(*answer.body), base);
			return out;
		}
		if (answer.refused) {
			out.status = status_of(*answer.refused);
			return out;
		}
		if (std::chrono::steady_clock::now() >= until) throw FetchError(FetchErrorKind::timeout, "memoria did not answer in time");
		throw FetchError(FetchErrorKind::connect, "memoria: " + std::string(celeritas::to_string(answer.lost)));
	};
}

} // namespace concordia::chain
