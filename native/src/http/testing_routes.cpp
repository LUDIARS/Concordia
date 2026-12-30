// Domain: http-interface
// 試験の占有と確認の口 (P7f)。説明は testing_routes.hpp。
#include "http/testing_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/zod_check.hpp"

#include <lapilli/text.hpp>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kTestingPath = "/v1/testing";
constexpr std::string_view kClaimPath = "/v1/testing/claim";
constexpr std::string_view kReleasePath = "/v1/testing/release";
constexpr std::string_view kConfirmPath = "/v1/confirm";
constexpr std::string_view kConfirmPrefix = "/v1/confirm/";
constexpr std::size_t kBodyLimit = 256 * 1024;
constexpr std::size_t kNoMax = static_cast<std::size_t>(-1);

ServerResponse json(int status, const Json& body) {
	auto response = ServerResponse::json(status, lapilli::json::stringify(body));
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

ServerResponse error(int status, const char* code) { return json(status, Json{{"error", code}}); }

ServerResponse answer(const LocalAnswer& local) { return json(local.status, local.body); }

std::optional<std::string> confirm_action_of(std::string_view path) {
	if (path.rfind(kConfirmPrefix, 0) != 0) return std::nullopt;
	const std::string action(path.substr(kConfirmPrefix.size()));
	if (action == "start" || action == "ok" || action == "ng") return action;
	return std::nullopt;
}

std::int64_t now_sec(const TestingRouteDeps& deps) { return deps.now_ms() / 1000; }

void log(const TestingRouteDeps& deps, const std::string& message) {
	if (deps.log) deps.log(message);
}

void changed(const TestingRouteDeps& deps) {
	if (!deps.on_changed) return;
	try {
		deps.on_changed();
	} catch (const std::exception& e) {
		log(deps, std::string("testing cards sync failed: ") + e.what());
	}
}

//TS 版 shared/text-integrity.ts の describeMojibakeRejection
std::string describe_mojibake_rejection(const std::string& field, const std::string& text) {
	std::size_t count = 0;
	for (std::size_t at = text.find("\xEF\xBF\xBD"); at != std::string::npos; at = text.find("\xEF\xBF\xBD", at + 3)) ++count;
	return field + " に文字化け (U+FFFD) が " + std::to_string(count) + " 文字含まれています。" +
		"送信経路で非 ASCII のバイトが失われているため、この内容は復元できません。" +
		"シェルの引数へ日本語を直接埋め込まず (curl -d '...' は argv 変換で壊れます)、" +
		"UTF-8 のファイルに書いてから `curl --data-binary @file.json` で送り直してください。";
}

bool object_body(const Json& body, zod::Issues& issues) {
	if (body.is_object()) return true;
	issues.form.push_back("Expected object, received " + zod::zod_type(body));
	return false;
}

Json claims_json(const std::vector<checkouts::TestClaim>& claims) {
	Json out = Json::array();
	for (const auto& claim : claims) out.push_back(checkouts::claim_json(claim));
	return out;
}

ServerResponse list_claims(const TestingRouteDeps& deps) {
	const auto active = deps.claims->list_active(now_sec(deps));
	if (!active) return error(500, "internal_error");
	return json(200, Json{{"claims", claims_json(*active)}});
}

ServerResponse claim(const TestingRouteDeps& deps, const ServerRequest& request) {
	const Json body = zod::read_body(request, kBodyLimit);
	zod::Issues issues;
	std::optional<std::string> session_id;
	std::optional<std::string> service;
	std::optional<std::string> branch;
	std::optional<std::string> note;
	if (object_body(body, issues)) {
		session_id = zod::check_string(body, "session_id", true, false, 1, kNoMax, issues);
		service = zod::check_string(body, "service", true, false, 1, 64, issues);
		//z.string().max(200).nullable().optional()
		if (const auto it = body.find("branch"); it != body.end() && !it->is_null()) branch = zod::check_string(body, "branch", false, false, std::nullopt, 200, issues);
		//z.string().max(500).refine(U+FFFD を含まない).optional()。max に落ちても refine は走る (zod の dirty)
		if (const auto it = body.find("note"); it != body.end()) {
			note = zod::check_string(body, "note", false, false, std::nullopt, 500, issues);
			if (it->is_string()) {
				const auto text = it->get<std::string>();
				if (text.find("\xEF\xBF\xBD") != std::string::npos) {
					issues.field("note", describe_mojibake_rejection("note", text));
					note.reset();
				}
			}
		}
	}
	if (!issues.empty()) return issues.response();
	const auto note_text = note.value_or("");
	const auto result = deps.claims->claim(*service, *session_id, branch, note_text, now_sec(deps));
	if (!result.conflicts.empty()) {
		//交通整備: 相手の存在を知らせる (一報。錠ではない)
		if (deps.on_conflict) {
			try {
				deps.on_conflict(*service, *session_id, note_text, result.conflicts);
			} catch (const std::exception& e) {
				log(deps, std::string("testing conflict notice failed: ") + e.what());
			}
		}
		log(deps, "testing claim conflict service=" + *service + " claimer=" + *session_id + " holders=" + std::to_string(result.conflicts.size()));
	} else {
		log(deps, "testing claim service=" + *service + " session=" + *session_id);
	}
	changed(deps);
	return json(200, Json{{"ok", true}, {"claim", checkouts::claim_json(result.claim)}, {"conflicts", claims_json(result.conflicts)}});
}

ServerResponse release(const TestingRouteDeps& deps, const ServerRequest& request) {
	const Json body = zod::read_body(request, kBodyLimit);
	zod::Issues issues;
	std::optional<std::string> session_id;
	std::optional<std::string> service;
	if (object_body(body, issues)) {
		session_id = zod::check_string(body, "session_id", true, false, 1, kNoMax, issues);
		service = zod::check_string(body, "service", false, false, 1, 64, issues);
	}
	if (!issues.empty()) return issues.response();
	const auto released = deps.claims->release(*session_id, service, now_sec(deps));
	log(deps, "testing release session=" + *session_id + " service=" + service.value_or("*") + " released=" + std::to_string(released.released));
	changed(deps);
	return json(200, Json{{"ok", true}, {"released", released.released}});
}

} // namespace

Json workflow_disabled_body_test() {
	Json out = Json::object();
	out["error"] = "workflow_disabled";
	out["workflow"] = "test";
	out["reason"] = "ワークフロー \"TestWorkflow (テストフォーラム・テスト候補)\" は設定で無効です。 "
					"有効化するには admin.workflow.test.enabled (または env CONCORDIA_WORKFLOW_TEST_ENABLED) を有効にしてください。";
	out["setting_key"] = "admin.workflow.test.enabled";
	out["env_name"] = "CONCORDIA_WORKFLOW_TEST_ENABLED";
	return out;
}

bool testing_needs_lane(const ServerRequest& request) {
	return request.path == kTestingPath || request.path == kClaimPath || request.path == kReleasePath || request.path == kConfirmPath;
}

bool is_confirm_action(const ServerRequest& request) {
	return request.method == "POST" && confirm_action_of(request.path).has_value();
}

LocalAnswer confirm_list_local(const TestingRouteDeps& deps) {
	Json confirms = Json::array();
	for (const auto& run : deps.confirm->list()) confirms.push_back(release::confirm_run_json(run));
	return {200, Json{{"confirms", std::move(confirms)}}};
}

LocalAnswer confirm_action_local(const TestingRouteDeps& deps, const std::string& action, const Json& body, const std::string& principal) {
	if (!deps.workflow_enabled) return {409, workflow_disabled_body_test()};
	zod::Issues issues;
	std::optional<std::string> service;
	std::optional<std::string> session_id;
	std::optional<std::string> reason;
	if (object_body(body, issues)) {
		service = zod::check_string(body, "service", true, false, 1, 64, issues);
		session_id = zod::check_string(body, "session_id", false, false, std::nullopt, 120, issues);
		reason = zod::check_string(body, "reason", false, false, std::nullopt, 500, issues);
	}
	if (!issues.empty()) {
		const auto response = issues.response();
		return {response.status, lapilli::json::parse(response.body)};
	}
	//起動・停止を伴うので作業を宣言する。宣言は一報なので、ぶつかっても止めない
	const std::string claimant = session_id ? *session_id : "confirm:" + *service;
	if (deps.claims) {
		deps.claims->claim(*service, claimant, std::nullopt, "confirm " + action, now_sec(deps));
		changed(deps);
	}
	struct ReleaseGuard {
		const TestingRouteDeps& deps;
		const std::string& claimant;
		const std::string& service;
		~ReleaseGuard() {
			if (!deps.claims) return;
			try {
				deps.claims->release(claimant, service, now_sec(deps));
			} catch (const std::exception& e) {
				log(deps, std::string("confirm claim release failed: ") + e.what());
			}
			changed(deps);
		}
	} guard{deps, claimant, *service};
	release::ConfirmActionResult result;
	if (action == "start") {
		result = deps.confirm->start(*service, principal);
	} else if (action == "ok") {
		result = deps.confirm->ok(*service, principal);
	} else {
		result = deps.confirm->ng(*service, reason);
	}
	if (result.ok && deps.on_confirm_result) {
		try {
			deps.on_confirm_result(action, *service, principal, result);
		} catch (const std::exception& e) {
			log(deps, std::string("confirm result notice failed: ") + e.what());
		}
	}
	return {result.ok ? 200 : 409, release::confirm_action_json(result)};
}

std::optional<ServerResponse> handle_testing(const TestingRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto& path = request.path;
	const bool testing = path == kTestingPath || path == kClaimPath || path == kReleasePath;
	const auto action = confirm_action_of(path);
	const bool confirm = path == kConfirmPath || action.has_value();
	if ((testing && deps.claims == nullptr) || (confirm && deps.confirm == nullptr) || (!testing && !confirm)) return std::nullopt;
	try {
		if (path == kTestingPath) {
			if (!is_read(request)) return error(405, "method_not_allowed");
			return list_claims(deps);
		}
		if (path == kConfirmPath) {
			if (!is_read(request)) return error(405, "method_not_allowed");
			return answer(confirm_list_local(deps));
		}
		if (request.method != "POST") return error(405, "method_not_allowed");
		if (!deps.workflow_enabled) return json(409, workflow_disabled_body_test());
		if (path == kClaimPath) return claim(deps, request);
		if (path == kReleasePath) return release(deps, request);
		const auto proof = human_proof(context);
		if (proof.rejection) return proof.rejection;
		return answer(confirm_action_local(deps, *action, zod::read_body(request, kBodyLimit), proof.principal));
	} catch (const std::exception& e) {
		log(deps, "testing route " + request.method + " " + path + " failed: " + e.what());
		return error(500, "internal_error");
	}
}

} // namespace concordia::http
