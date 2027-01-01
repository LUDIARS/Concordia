// Domain: ana-engine
#include "ana/surface/routes.hpp"

#include "ana/surface/answers.hpp"
#include "ana/surface/page.hpp"
#include "ana/surface/views.hpp"
#include "ana/surface/workflow_routes.hpp"
#include "shared/text.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <charconv>

namespace concordia::ana::surface {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr std::size_t kMaxBody = 64 * 1024;
constexpr std::int64_t kMaxRuns = 200;
constexpr std::int64_t kDefaultRuns = 50;
constexpr std::int64_t kMaxHours = 24 * 90;
constexpr std::int64_t kDefaultHours = 24 * 7;
constexpr const char* kOperator = "operator";

ServerResponse json(int status, const Json& body) {
	auto response = ServerResponse::json(status, lapilli::json::stringify(body));
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}
ServerResponse error(int status, const std::string& name, const std::string& message) { return json(status, {{"error", name}, {"message", message}}); }
ServerResponse not_found() { return error(404, "not_found", "ここには何も無い"); }
ServerResponse respond(const Outcome& outcome) {
	if (outcome) return json(200, *outcome);
	const auto& refusal = outcome.error();
	Json body = {{"error", refusal.error}, {"message", refusal.message}};
	if (!refusal.problems.empty()) {
		body["problems"] = Json::array();
		for (const auto& problem : refusal.problems) body["problems"].push_back({{"path", problem.path}, {"message", problem.message}});
	}
	return json(refusal.status, body);
}

std::vector<std::string_view> segments(std::string_view path) {
	std::vector<std::string_view> out;
	while (!path.empty()) {
		path.remove_prefix(1);	//先頭の '/'
		const auto end = path.find('/');
		out.push_back(path.substr(0, end));
		path = end == std::string_view::npos ? std::string_view() : path.substr(end);
	}
	return out;
}

std::optional<std::string> query(const ServerRequest& request, std::string_view name) {
	return lapilli::url::query_get(lapilli::url::parse_query(request.query), name);
}
Allowed<std::int64_t> number(const ServerRequest& request, const char* name, std::int64_t fallback, std::int64_t max) {
	const auto text = query(request, name);
	if (!text) return fallback;
	std::int64_t value = 0;
	const auto [end, code] = std::from_chars(text->data(), text->data() + text->size(), value);
	if (code != std::errc() || end != text->data() + text->size() || value < 1 || value > max) {
		return refuse(422, "invalid_input", std::string(name) + " は 1〜" + std::to_string(max) + " の整数");
	}
	return value;
}

//別のサイトの画面からの書込を止める。Cookie だけで動く SSO の人には、同じオリジンの証拠を必ず求める
std::optional<Refusal> forged(const ServerRequest& request, const http::RequestContext& context) {
	const auto site = request.header("sec-fetch-site");
	const Refusal refused{403, "cross_origin", "同じオリジンの画面から送信してください", {}};
	if (site && *site != "same-origin") return refused;
	if (context.web_identity && (!site || request.header("origin") != "https://" + request.header("host").value_or("localhost"))) return refused;
	return std::nullopt;
}

Allowed<Json> body_of(const ServerRequest& request) {
	if (request.body.size() > kMaxBody) return refuse(413, "too_large", "本文が大きすぎる");
	const auto type = request.header("content-type").value_or("");
	if (lapilli::text::ascii_lower(lapilli::text::js_trim(type.substr(0, type.find(';')))) != "application/json") {
		return refuse(415, "json_required", "Content-Type: application/json が要る");
	}
	auto body = lapilli::json::try_parse(request.body);
	if (!body || !body->is_object()) return refuse(400, "invalid_json", "JSON の map が要る");
	return std::move(*body);
}

//1 回の操作に要るもの
struct Operator {
	Runtime& runtime;
	Person person;

	[[nodiscard]] bool operates(const std::string& project) const { return runtime.config().has_role(person.id, kOperator, project); }

	Allowed<Work> work_to_operate(const std::string& id) const {
		std::optional<Work> work;
		runtime.read([&](LedgerTx& tx) { work = ledger::work(tx, id); });
		if (!work) return refuse(404, "work_not_found", "仕事が無い");
		if (!operates(work->project)) return refuse(403, "forbidden", "このプロジェクトを運営する役割が無い");
		return std::move(*work);
	}

	Outcome start(const Json& body) const;
	Outcome again(const std::string& run, const Json& body) const;
	Outcome started(const StartRequest& request) const;
	Outcome act(const std::string& run, std::string_view action, const Json& body) const;
	Outcome answer(const std::string& decision, const Json& body) const;
	Outcome receive_transfer(const std::string& work, const Json& body) const;
	Outcome rebase(const std::string& work, const Json& body) const;
};

Allowed<TaskBasis> read_basis(const Runtime& runtime, const std::string& project, const std::string& task) {
	auto basis = runtime.basis({runtime.config().tenant, project, task});
	if (basis) return std::move(basis->basis);
	const auto& failure = basis.error();
	const int status = failure.kind == BasisFailureKind::not_found ? 404
		: failure.kind == BasisFailureKind::invalid_reference ? 422
		: failure.kind == BasisFailureKind::unavailable ? 503 : 409;
	return refuse(status, "task_" + std::string(name_of(failure.kind)), failure.message);
}

int status_of_start(const std::string& code) {
	if (code == "unknown-flow") return 404;
	if (code == "forbidden") return 403;
	if (code == "invalid" || code == "needs-mapping" || code == "needs-confirmation") return 422;
	return 409;	//unready・busy・conflict
}

Outcome Operator::start(const Json& body) const {
	ObjectReader r(body, "body", {"project", "flow", "flowDigest", "startKey", "inputs", "entity", "title", "taskId", "publicationTargetId", "criteria", "preconditionsConfirmed"});
	StartRequest request;
	request.person = person;
	request.project = r.id("project");
	request.flow = r.name("flow");
	if (r.has("flowDigest")) request.flow_digest = r.hash("flowDigest");
	request.start_key = r.id("startKey");
	if (const Json* inputs = r.optional_member("inputs")) {
		if (inputs->is_object()) request.inputs = *inputs;
		else r.fail("inputs", "map が要る");
	}
	request.entity = r.optional_id("entity").value_or("");
	request.title = r.optional_text("title").value_or("");
	const auto task = r.optional_id("taskId");
	const auto target_id = r.optional_id("publicationTargetId");
	if (const Json* criteria = r.optional_member("criteria")) {
		if (!criteria->is_object() || criteria->size() > 64) r.fail("criteria", "完了条件の ID → フローの条件の ID の map が要る");
		else {
			for (const auto& [id, to] : criteria->items()) {
				if (is_id(id) && to.is_string() && is_id(to.get_ref<const std::string&>())) request.criteria.emplace(id, to.get<std::string>());
				else r.fail("criteria", "ID だけ");
			}
		}
	}
	if (r.has("preconditionsConfirmed")) request.preconditions_confirmed = r.boolean("preconditionsConfirmed");
	if (!r.ok()) return invalid(*r.error());
	//権限の無い人のために Actio を読みに行かない
	if (!operates(request.project)) return refuse(403, "forbidden", "このプロジェクトのフローを始める役割が無い");
	if (auto refused = workflow_start_problem(runtime, request)) return std::unexpected(std::move(*refused));
	if (target_id) {
		const auto* target = runtime.config().target(request.project, *target_id);
		if (target == nullptr) return refuse(422, "unknown_target", "登録の無い公開の対象: " + *target_id);
		request.publication = target->remote.target;
	}
	if (task) {
		auto basis = read_basis(runtime, request.project, *task);
		if (!basis) return std::unexpected(basis.error());
		if (request.title.empty()) request.title = basis->goal;
		request.basis = std::move(*basis);
	}
	if (request.title.empty()) return refuse(422, "invalid_input", "taskId が無いときは title が要る");
	return started(request);
}

Outcome Operator::started(const StartRequest& request) const {
	const auto started = runtime.engine().start(request);
	if (!started) {
		std::string message = started.error().message;
		for (const auto& problem : started.error().errors) message += "\n" + problem.text();
		return refuse(status_of_start(started.error().code), started.error().code, std::move(message));
	}
	return Json{{"run", run_summary(runtime, started->run)}, {"existing", started->existing}};
}

Outcome Operator::again(const std::string& id, const Json& body) const {
	ObjectReader r(body, "body", {"startKey"});
	StartRequest request;
	request.person = person;
	request.start_key = r.id("startKey");
	if (!r.ok()) return invalid(*r.error());
	std::optional<Run> before;
	std::string problem;
	runtime.read([&](LedgerTx& tx) {
		before = ledger::run(tx, id);
		if (!before) return;
		problem = replay_problem(tx, *before);
		const auto work = ledger::work(tx, before->work);
		request.title = work ? work->title : before->flow;
	});
	if (!before) return refuse(404, "run_not_found", "run が無い");
	if (!operates(before->project)) return refuse(403, "forbidden", "このプロジェクトのフローを始める役割が無い");
	if (!is_terminal(before->status)) problem = "まだ終わっていない";
	if (!problem.empty()) return refuse(409, "not_possible_now", problem);
	const auto flows = runtime.engine().flows();
	const auto now = std::ranges::find(flows, before->flow, &FlowDefinition::flow);
	if (now == flows.end() || now->digest != before->flow_digest) {
		return refuse(409, "version_changed", "この実行は v" + std::to_string(before->flow_rev) + " で動いた。もう一度動かすには、その版を動かせる版にする" + (now == flows.end() ? "" : " (いまは v" + std::to_string(now->rev) + ")"));
	}
	request.project = before->project;
	request.flow = before->flow;
	request.flow_digest = before->flow_digest;
	request.entity = before->entity;
	request.inputs = before->inputs;
	request.replay_of = before->id;
	return started(request);
}

Outcome Operator::act(const std::string& run, std::string_view action, const Json& body) const {
	const bool cancels = action == "cancel";
	const ObjectReader closed(body, "body", {});
	ObjectReader r(body, "body", {"reason"});
	const auto reason = r.optional_name("reason").value_or("requested");
	if (const auto& problem = cancels ? r.error() : closed.error()) return invalid(*problem);
	auto& engine = runtime.engine();
	const auto acted = cancels ? engine.cancel(run, person, reason)
		: action == "pause" ? engine.pause(run, person)
		: action == "resume" ? engine.resume(run, person)
		: action == "recheck" ? engine.recheck(run, person) : engine.reauthenticate(run, person);
	if (acted) return Json{{"run", run_summary(runtime, *acted)}};
	//断った理由は文でしか返らないので、run と役割を見て分ける
	std::optional<Run> known;
	runtime.read([&](LedgerTx& tx) { known = ledger::run(tx, run); });
	if (!known) return refuse(404, "run_not_found", acted.error());
	if (person.id != known->requester && !operates(known->project)) return refuse(403, "forbidden", acted.error());
	return refuse(409, "not_possible_now", acted.error());
}

int status_of_answer(AnswerOutcome outcome) {
	switch (outcome) {
	case AnswerOutcome::allowed:
	case AnswerOutcome::denied:
	case AnswerOutcome::held:
	case AnswerOutcome::replayed:
	case AnswerOutcome::cancelling: return 200;
	case AnswerOutcome::not_found: return 404;
	case AnswerOutcome::unverified:
	case AnswerOutcome::forbidden: return 403;
	default: return 409;	//期限切れ・別の回答・版の置換・run が先に進んでいる
	}
}

Outcome Operator::answer(const std::string& decision, const Json& body) const {
	ObjectReader r(body, "body", {"rev", "choice", "reason"});
	AnswerRequest request;
	request.decision = decision;
	request.person = person;
	request.rev = r.integer("rev", 1, kMaxSafeInteger);
	request.choice = parse_decision_choice(r.one_of("choice", {"allow", "deny", "hold", "request-cancel"})).value_or(DecisionChoice::hold);
	request.reason = r.optional_name("reason").value_or("");
	if (!r.ok()) return invalid(*r.error());
	const auto reply = runtime.engine().answer(request);
	const auto status = status_of_answer(reply.outcome);
	if (status != 200) return refuse(status, std::string(name_of(reply.outcome)), reply.message);
	Json out = {{"outcome", std::string(name_of(reply.outcome))}, {"message", reply.message}};
	if (reply.run) out["run"] = run_summary(runtime, *reply.run);
	return out;
}

Outcome Operator::receive_transfer(const std::string& id, const Json& body) const {
	const auto work = work_to_operate(id);
	if (!work) return std::unexpected(work.error());
	if (!work->publication) return refuse(409, "no_publication", "公開の対象を固定した仕事ではない");
	PublicationBundle empty;
	empty.work_id = id;
	empty.target = *work->publication;
	auto part = to_json(empty);
	part["transfer"] = body;
	const auto parsed = parse_publication_bundle(part);
	if (!parsed) return invalid(parsed.error());
	if (parsed->transfer->work_id != id || parsed->transfer->repo_id != work->publication->repo_id) {
		return refuse(422, "wrong_work", "搬送受領証が、この仕事かこの公開の対象のものではない");
	}
	if (const auto refused = runtime.engine().add_evidence(id, part)) return refuse(409, "not_accepted", refused->text());
	return Json{{"accepted", true}};
}

Outcome Operator::rebase(const std::string& id, const Json& body) const {
	if (const ObjectReader r(body, "body", {}); !r.ok()) return invalid(*r.error());
	const auto work = work_to_operate(id);
	if (!work) return std::unexpected(work.error());
	if (!work->basis) return refuse(409, "no_task", "タスクに結び付いた仕事ではない");
	if (!work->open) return refuse(409, "closed", "この仕事は終わっている");
	const auto basis = read_basis(runtime, work->project, work->basis->task_id);
	if (!basis) return std::unexpected(basis.error());
	const bool changed = !(*basis == *work->basis);
	runtime.engine().rebase(id, *basis);
	return Json{{"changed", changed}, {"revision", basis->revision}};
}

//path は /v1/ana の下の節
std::optional<ServerResponse> read_route(Runtime& runtime, const Person& person, const ServerRequest& request, const std::vector<std::string_view>& path) {
	if (const auto found = read_workflows(runtime, person, path, query(request, "project"))) return respond(*found);
	if (path.size() == 2 && path[0] == "runs") {
		const auto view = run_view(runtime, std::string(path[1]));
		return view ? json(200, *view) : error(404, "run_not_found", "run が無い");
	}
	if (path.size() == 4 && path[0] == "runs" && path[2] == "replies") {
		//外から来た文なので、そのプロジェクトに役割のある人にだけ見せる。無い物と、見せられない物を分けない
		const auto reply = runtime.task_reply(std::string(path[3]));
		const bool theirs = reply && reply->run == path[1] && person.verified && runtime.config().has_any_role(person.id, reply->project);
		return theirs ? json(200, reply_json(*reply)) : error(404, "reply_not_found", "返事が無いか、見る役割が無い");
	}
	if (path.size() != 1) return std::nullopt;
	if (path[0] == "runs") {
		const auto limit = number(request, "limit", kDefaultRuns, kMaxRuns);
		return respond(limit ? Outcome(runs_view(runtime, *limit)) : std::unexpected(limit.error()));
	}
	if (path[0] == "decisions") {
		auto view = decisions_view(runtime, person);
		view["viewer"] = {{"verified", person.verified}};
		return json(200, view);
	}
	if (path[0] == "services") return json(200, services_view(runtime));
	if (path[0] == "control") {
		//どの環境がどのプロジェクトの物かを決める所がまだ無い。分けて見せられないので、全部を運営する人だけに答える
		if (!person.verified || !runtime.config().has_role(person.id, kOperator, "*")) return error(403, "forbidden", "全部のプロジェクトを運営する人だけが見られる");
		return json(200, runtime.control());
	}
	if (path[0] == "flows") {
		const auto project = query(request, "project");
		if (project && !is_id(*project)) return error(422, "invalid_input", "project の形が違う");
		return json(200, flows_view(runtime, project));
	}
	if (path[0] == "metrics") {
		const auto hours = number(request, "sinceHours", kDefaultHours, kMaxHours);
		return respond(hours ? Outcome(metrics_view(runtime, *hours)) : std::unexpected(hours.error()));
	}
	return std::nullopt;
}

//道に当たる操作。無ければ空
std::function<Outcome(const Operator&, const Json&)> operation_of(const Runtime& runtime, const std::vector<std::string_view>& path) {
	if (auto found = workflow_operation(runtime, path)) return [found = std::move(found)](const Operator& by, const Json& body) { return found(by.runtime, by.person, body); };
	if (path.size() == 1 && path[0] == "runs") return [](const Operator& by, const Json& body) { return by.start(body); };
	if (path.size() == 2 && path[0] == "decisions") return [id = std::string(path[1])](const Operator& by, const Json& body) { return by.answer(id, body); };
	if (path.size() != 3) return {};
	const std::string id(path[1]);
	const std::string action(path[2]);
	if (path[0] == "runs" && (action == "cancel" || action == "pause" || action == "resume" || action == "recheck" || action == "reauthenticate")) {
		return [id, action](const Operator& by, const Json& body) { return by.act(id, action, body); };
	}
	if (path[0] == "runs" && action == "again") return [id](const Operator& by, const Json& body) { return by.again(id, body); };
	if (path[0] == "works" && action == "transfer-receipt") return [id](const Operator& by, const Json& body) { return by.receive_transfer(id, body); };
	if (path[0] == "works" && action == "rebase") return [id](const Operator& by, const Json& body) { return by.rebase(id, body); };
	return {};
}

ServerResponse api(Runtime& runtime, const config::ModeDecision& mode, const ServerRequest& request, const http::RequestContext& context) {
	auto path = segments(request.path);
	path.erase(path.begin(), path.begin() + 2);	//v1・ana
	const auto person = person_of(mode, context);
	if (request.method == "GET" || request.method == "HEAD") {
		if (auto response = read_route(runtime, person, request, path)) return std::move(*response);
		return operation_of(runtime, path) ? error(405, "method_not_allowed", "POST で送る") : not_found();
	}
	const auto operation = operation_of(runtime, path);
	if (request.method != "POST") return error(405, "method_not_allowed", "GET か POST だけ");
	if (!operation) return not_found();
	if (const auto refused = forged(request, context)) return respond(std::unexpected(*refused));
	if (!person.verified) {
		const char* how = mode.mode == config::Mode::solo ? "本人と確かめられないので操作できません。管理トークンを示してください" : "本人と確かめられないので操作できません。公開ホストから Cernere で入ってください";
		return error(403, "identity_required", how);
	}
	const auto body = body_of(request);
	if (!body) return respond(std::unexpected(body.error()));
	const auto response = respond(operation({runtime, person}, *body));
	runtime.wake();
	return response;
}

ServerResponse page(const Runtime& runtime, const ServerRequest& request) {
	if (request.method != "GET" && request.method != "HEAD") return error(405, "method_not_allowed", "GET だけ");
	const auto nonce = shared::random_uuid();
	const bool studio = request.path == "/ana/workflows";
	const web::Screens screens{runtime.loops_page(), true, runtime.fronts_page(), runtime.joins_page()};
	auto response = ServerResponse::text(200, studio ? workflow_html(nonce, screens, runtime.workflows() != nullptr) : page_html(nonce, screens), "text/html; charset=utf-8");
	const std::pair<const char*, std::string> headers[] = {{"cache-control", "no-store"},
		{"content-security-policy", "default-src 'none'; script-src 'nonce-" + nonce + "'; style-src 'nonce-" + nonce +
			"'; connect-src '" + (studio && runtime.workflows() == nullptr ? "none" : "self") + "'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'"},
		{"referrer-policy", "no-referrer"}, {"x-content-type-options", "nosniff"}};
	for (const auto& [name, value] : headers) lapilli::http::set_header(response.headers, name, value);
	return response;
}

bool under(std::string_view path, std::string_view root) { return path == root || (path.starts_with(root) && path[root.size()] == '/'); }

} // namespace

bool owns(std::string_view path) { return under(path, "/ana") || under(path, "/v1/ana"); }

Person person_of(const config::ModeDecision& mode, const http::RequestContext& context) {
	if (context.web_identity) return {context.web_identity->user_id, true};
	const bool token = context.admin_actor == web_sso::AdminActor::Allowed;
	if (token && mode.mode == config::Mode::solo && mode.owner_cernere_user_id) return {*mode.owner_cernere_user_id, true};
	return {};
}

ServerResponse handle(Runtime& runtime, const config::ModeDecision& mode, const ServerRequest& request, const http::RequestContext& context) {
	//公開側には、組み込んでいないときと同じ答えを返す
	if (context.public_side && !(runtime.config().public_host && context.web_identity)) return ServerResponse::json(404, R"({"error":"not_found"})");
	try {
		if (request.path == "/ana" || request.path == "/ana/workflows") return page(runtime, request);
		if (under(request.path, "/v1/ana")) return api(runtime, mode, request, context);
		return not_found();
	} catch (const std::exception& failure) {
		runtime.log(std::string("ana route failed: ") + failure.what());
		return error(500, "internal_error", "処理できなかった。操作が受け付けられたかは、画面で確かめてください");
	}
}

lapilli::http::Handler wrap(Runtime& runtime, config::ModeDecision mode, const http::Access& access, lapilli::http::Handler next) {
	auto own = http::lane_handler(
		[&runtime, &access, mode = std::move(mode)](const ServerRequest& request) {
			return http::answer(access, [&runtime, &mode](const ServerRequest& r, const http::RequestContext& context) { return handle(runtime, mode, r, context); }, request);
		},
		[](const ServerRequest&) { return true; }, runtime.lane());
	return [own = std::move(own), next = std::move(next)](ServerRequest&& request, lapilli::http::Responder responder) {
		(owns(request.path) ? own : next)(std::move(request), std::move(responder));
	};
}

} // namespace concordia::ana::surface
