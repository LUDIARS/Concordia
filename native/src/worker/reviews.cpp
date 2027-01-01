// Domain: execution-worker
// @implements SPEC-CC-REVIEW-RELAY-WORKER
#include "worker/reviews.hpp"

#include "review_relay/ask.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <utility>

namespace concordia::worker {

using lapilli::Json;
using review_relay::text_of;

namespace {

constexpr std::chrono::milliseconds kConnectWithin{3'000};
constexpr std::chrono::milliseconds kWithin{60'000};	//提出は、別の PR の記録が済むのを待つことがある
constexpr std::size_t kMostBytes = std::size_t{16} * 1024 * 1024;	//PR 1 件は、解析の結果を含めて数 MB になる
constexpr std::size_t kMostCode = 64;

bool pending(const std::string& check) { return check == "queued" || check == "running"; }

//Revisor の失敗の名前 (REVISOR_…)。ほかの文は、管制へ送らない
std::string code_of(const Json& body) {
	auto code = text_of(body, "code");
	const bool good = code.starts_with("REVISOR_") && code.size() <= kMostCode && code.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789") == std::string::npos;
	return good ? code : std::string();
}

std::string error_of(const ControlAnswer& answer) { return text_of(lapilli::json::try_parse(answer.body).value_or(Json()), "error"); }

Json pull_request_of(const Json& body) {
	const auto it = body.is_object() ? body.find("pullRequest") : body.end();
	return body.is_object() && it != body.end() && it->is_object() ? *it : Json(nullptr);
}

} // namespace

Reviews::Reviews(Options options) : options_(std::move(options)), thread_([this](const std::stop_token& stop) { work(stop); }) {}
Reviews::~Reviews() { thread_.request_stop(); }

void Reviews::work(const std::stop_token& stop) {
	auto pause = options_.idle;
	while (!stop.stop_requested()) {
		const auto busy = step(stop);
		pause = !busy ? std::min(pause * 2, options_.longest) : *busy ? options_.active : options_.idle;
		std::unique_lock lock(mutex_);
		wake_.wait_for(lock, stop, pause, [] { return false; });
	}
}

std::optional<bool> Reviews::step(const std::stop_token& stop) {
	const auto answer = options_.control->put(chain::RelayCall::Review, lapilli::json::stringify(Json{{"contract", review_relay::kContract}, {"op", "work"}}));
	const auto body = lapilli::json::try_parse(answer.body).value_or(Json());
	const auto orders = body.is_object() ? body.find("orders") : body.end();
	if (answer.status != 200 || !body.is_object() || orders == body.end() || !orders->is_array()) {
		if (const auto why = text_of(body, "error"); std::exchange(refused_, why) != why) options_.log("管制は審査の頼みを渡さない (" + why + ")");
		return std::nullopt;
	}
	refused_.clear();
	for (const auto& order : *orders) {
		if (stop.stop_requested()) break;
		if (order.is_object()) advance(order);
	}
	return !orders->empty();
}

void Reviews::advance(const Json& order) {
	const auto state = text_of(order, "state");
	if (state == "reviewing") return follow(order);
	//この PC の鍵で送るので、管制が確かめた形も、送る前に自分で確かめる
	if (!review_relay::read_ask(text_of(order, "kind"), order.value("ask", Json()))) return fail(order, "invalid_ask");
	if (state == "waiting") start(order);
	else if (state == "asking") ask(order, text_of(order, "before"));
}

void Reviews::start(const Json& order) {
	std::string before;
	if (text_of(order, "kind") == review_relay::kReview) {
		const auto& asked = order.at("ask");
		const auto pr = read(order, text_of(asked, "localPrId"));
		if (!pr) return;
		if (text_of(*pr, "status") != "open") return fail(order, "not_open");
		if (text_of(*pr, "headSha") != text_of(asked, "headSha")) return fail(order, "head_moved");
		if (pending(text_of(*pr, "checkStatus"))) return fail(order, "review_in_progress");
		before = text_of(*pr, "jobId");
	}
	//ここで書けなければ、Revisor には何も頼まない
	const auto begun = tell(order, "begin", before.empty() ? Json::object() : Json{{"before", before}});
	if (begun && begun->status == 200) ask(order, before);
}

//前に頼んだ物の答えを失っていても、2 度は始めない。同じ head の提出は Revisor が 1 つにまとめ、やり直しは審査の番号が変わったかで見分ける
void Reviews::ask(const Json& order, const std::string& before) {
	const auto& asked = order.at("ask");
	std::string path = "/v1/local-prs";
	Json body = Json::object();
	if (text_of(order, "kind") == review_relay::kReview) {
		const auto id = text_of(asked, "localPrId");
		const auto pr = read(order, id);
		if (!pr) return;
		if (text_of(*pr, "headSha") != text_of(asked, "headSha")) return fail(order, "head_moved");
		if (text_of(*pr, "jobId") != before) return accept(order, *pr);
		path += "/" + lapilli::url::encode_uri_component(id) + "/retry";
	} else {
		for (const auto& [from, to] : {std::pair{"repository", "repository"}, std::pair{"headRef", "head_ref"}, std::pair{"baseRef", "base_ref"}, std::pair{"title", "title"}, std::pair{"body", "body"}, std::pair{"author", "author"}}) {
			if (const auto value = text_of(asked, from); !value.empty()) body[to] = value;
		}
	}
	const auto said = options_.revisor(path, body);
	if (!said || said->status >= 500) return;	//届いたか分からない。次に見る時に、同じ所からやり直す
	if (said->status == 401 || said->status == 403) return fail(order, "revisor_unauthorized");
	const auto pr = pull_request_of(said->body);
	if (said->status >= 300 || pr.is_null()) {
		const auto code = code_of(said->body);
		return fail(order, code.empty() ? "revisor_refused" : code);
	}
	accept(order, pr);
}

void Reviews::follow(const Json& order) {
	const auto pr = read(order, text_of(order.value("pr", Json()), "localPrId"));
	if (!pr) return;
	const auto head = text_of(*pr, "headSha");
	const bool same = head == text_of(order.at("pr"), "headSha");
	//受け付けた head のまま、まだ終わっていない間は待つ
	if (same && pending(text_of(*pr, "checkStatus")) && text_of(*pr, "status") == "open") return;
	const auto told = tell(order, "close", Json{{"review", {{"checkStatus", text_of(*pr, "checkStatus")}, {"prStatus", text_of(*pr, "status")}, {"headSha", head}, {"reviewedHeadSha", text_of(*pr, "reviewedHeadSha")}}}});
	if (told && told->status == 200) options_.log(text_of(order, "id") + " の審査の結果を返した");
	if (told && told->status == 400) fail(order, "revisor_unreadable");
}

std::optional<Json> Reviews::read(const Json& order, const std::string& local_pr) {
	const auto said = options_.revisor("/v1/local-prs/" + lapilli::url::encode_uri_component(local_pr), nullptr);
	if (!said) return std::nullopt;
	if (said->status == 404) {
		fail(order, "not_found");
		return std::nullopt;
	}
	auto pr = said->status == 200 ? pull_request_of(said->body) : Json(nullptr);
	return pr.is_null() ? std::nullopt : std::optional(std::move(pr));
}

void Reviews::accept(const Json& order, const Json& pr) {
	Json out{{"localPrId", text_of(pr, "id")}, {"number", pr.value("number", Json(nullptr))}, {"headSha", text_of(pr, "headSha")}};
	if (const auto job = text_of(pr, "jobId"); !job.empty()) out["jobId"] = job;
	const auto told = tell(order, "accepted", Json{{"pr", std::move(out)}});
	if (!told) return;
	if (told->status == 200) return options_.log(text_of(order, "id") + " を Revisor が受け付けた");
	//受け付けた物が、頼みと合わない。読んでから頼むまでの間に head が動いた時など
	if (told->status == 400) fail(order, "revisor_unreadable");
	else if (error_of(*told) == "other_review") fail(order, "head_moved");
}

void Reviews::fail(const Json& order, const std::string& reason) {
	options_.log(text_of(order, "id") + " を頼めない (" + reason + ")");
	(void)tell(order, "close", Json{{"reason", reason}});
}

std::optional<ControlAnswer> Reviews::tell(const Json& order, const char* op, Json more) {
	more["contract"] = review_relay::kContract;
	more["op"] = op;
	more["id"] = text_of(order, "id");
	auto answer = options_.control->put(chain::RelayCall::Review, lapilli::json::stringify(more));
	if (answer.status >= 500) return std::nullopt;	//管制が受けたかは、次に頼みを聞けば分かる
	if (answer.status != 200) options_.log(text_of(order, "id") + " の " + op + " を管制が断った (" + error_of(answer) + ")");
	return answer;
}

Reviews::AskReviewer local_reviewer(std::string base, std::string token, std::shared_ptr<const std::atomic<bool>> stopping) {
	return [base = std::move(base), token = std::move(token), stopping = std::move(stopping)](const std::string& path, const Json& body) -> std::optional<Reviews::Said> {
		lapilli::http::ClientRequest request;
		request.url = base + path;
		if (!body.is_null()) {
			request.method = "POST";
			request.headers.emplace_back("content-type", "application/json");
			request.headers.emplace_back("authorization", "Bearer " + token);	//読む時は付けない
			request.body = lapilli::json::stringify(body);
		}
		request.connect_timeout = kConnectWithin;
		request.timeout = kWithin;
		request.max_body = kMostBytes;
		request.user_agent = "concordia-worker";
		request.cancel = stopping.get();
		const auto response = lapilli::http::try_fetch(request);
		if (!response) return std::nullopt;
		return Reviews::Said{response->status, lapilli::json::try_parse(response->body).value_or(Json())};
	};
}

} // namespace concordia::worker
