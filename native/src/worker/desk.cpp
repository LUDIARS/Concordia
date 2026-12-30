// Domain: execution-worker
#include "worker/desk.hpp"

#include "harness_events/batch.hpp"

#include <exception>
#include <optional>
#include <string_view>

namespace concordia::worker {

using lapilli::Json;
using session_runs::AttemptCall;
using session_runs::LauncherCall;

namespace {

constexpr std::size_t kMaxName = 300;
constexpr std::size_t kMaxSecret = 512;

ControlAnswer said(int status, const Json& body) { return {status, lapilli::json::stringify(body)}; }
ControlAnswer error(int status, const char* name) { return said(status, Json{{"error", name}}); }

//無いか、文字列でないか、長すぎれば空
std::string text(const Json& object, const char* name, std::size_t max) {
	const auto it = object.find(name);
	if (it == object.end() || !it->is_string()) return {};
	auto out = it->get<std::string>();
	return out.size() > max ? std::string() : out;
}
bool flag(const Json& object, const char* name) {
	const auto it = object.find(name);
	return it != object.end() && it->is_boolean() && it->get<bool>();
}
std::optional<Json> object_of(const std::string& body) {
	auto value = lapilli::json::try_parse(body);
	if (!value || !value->is_object()) return std::nullopt;
	return value;
}
//管制の台帳が何も変わっていないと分かる答え
bool untouched(int status) { return status == 503 || (status >= 400 && status < 500); }
//同じ物を送り直しても変わらない断り
bool is_final(int status) { return status >= 400 && status < 500; }

} // namespace

ControlAnswer Desk::answer(const Json& ask) {
	if (!ask.is_object() || text(ask, "contract", 64) != kDoorContract) return error(400, "contract_unsupported");
	const auto call = text(ask, "call", 16);
	const auto body = text(ask, "body", call == "think" ? chain::kThinkMaxBody : chain::kRunRelayMaxBody);
	try {
		if (call == "status") return said(200, status());
		if (call == "harness") return harness(body);
		if (call == "think") return body.empty() ? error(400, "invalid_body") : options_.control->put(chain::RelayCall::Think, body);	//中身には投稿や記事が入る。ログにも出さない
		if (call == "loop") return body.empty() ? error(400, "invalid_body") : options_.control->put(chain::RelayCall::Loop, body);
		if (call == "declare") {
			const auto refused = options_.capabilities->declare(body);
			return refused.empty() ? said(200, Json{{"ok", true}}) : said(400, Json{{"error", "invalid_body"}, {"detail", refused}});
		}
		if (const auto launcher = session_runs::parse_launcher_call(call)) {
			const auto site = text(ask, "site", kMaxName);
			const auto token = text(ask, "token", kMaxSecret);
			if (site.empty() || token.empty()) return error(401, "unauthorized");
			if (*launcher == LauncherCall::Launch) return launch(site, token, body);
			if (*launcher == LauncherCall::Receipt) keep_receipt(body);
			return options_.control->launcher(*launcher, site, token, body);
		}
		const auto attempt = session_runs::parse_attempt_call(call);
		if (!attempt) return error(404, "not_found");
		if (*attempt == AttemptCall::Claim) return claim(body);
		const auto key = text(ask, "proof", kMaxSecret);
		if (key.empty()) return error(401, "unauthorized");
		return *attempt == AttemptCall::Report ? report(key, body) : finish(key, body);
	} catch (const std::exception& failed) {
		//控えを使えない。許しも結果も、受け取ったと言わない
		if (options_.log) options_.log(std::string("the worker's record cannot be used: ") + failed.what());
		return error(503, "worker_record_unavailable");
	}
}

ControlAnswer Desk::launch(const std::string& site, const std::string& token, const std::string& body) {
	const auto ask = object_of(body);
	if (!ask) return error(400, "invalid_body");
	const Assignment assignment{.attempt_id = text(*ask, "attemptId", kMaxName), .ledger_epoch = text(*ask, "ledgerEpoch", kMaxName), .site = site, .service = text(*ask, "service", kMaxName),
		.operation = text(*ask, "operation", kMaxName), .profile = text(*ask, "profile", kMaxName), .target = text(*ask, "target", kMaxName), .request_hash = text(*ask, "requestHash", kMaxName)};
	if (assignment.attempt_id.empty() || assignment.target.empty()) return error(400, "invalid_body");
	//知っている割当は、許しが出たか、出たかもしれないか、出なかったか。どれも、もう一度は起動しない
	if (!options_.store->begin_launch(assignment)) return said(200, Json{{"ok", true}, {"granted", false}, {"reason", "already_launched"}, {"claimBy", nullptr}});
	auto answer = options_.control->launcher(LauncherCall::Launch, site, token, body);
	if (untouched(answer.status)) {
		options_.store->forget(assignment.attempt_id);
		return answer;
	}
	const auto told = answer.status == 200 ? object_of(answer.body) : std::nullopt;
	if (!told) {
		options_.store->set_step(assignment.attempt_id, Step::Unsure);
		return answer;
	}
	//残せなければ、ここで throw して、起動役には許しを渡さない
	options_.store->set_step(assignment.attempt_id, flag(*told, "granted") ? Step::Granted : Step::Refused);
	return answer;
}

void Desk::keep_receipt(const std::string& body) const {
	const auto receipt = object_of(body);
	if (!receipt) return;	//形は管制が断る
	const auto remote = text(*receipt, "remoteId", kMaxName);
	if (!remote.empty()) options_.store->received(text(*receipt, "attemptId", kMaxName), remote);
}

ControlAnswer Desk::claim(const std::string& body) {
	const auto ask = object_of(body);
	const auto attempt = ask ? text(*ask, "attemptId", kMaxName) : std::string();
	const auto nonce = ask ? text(*ask, "nonce", kMaxSecret) : std::string();
	if (attempt.empty() || nonce.empty()) return error(400, "invalid_body");
	if (!options_.store->begin_claim(attempt, nonce)) return said(200, Json{{"ok", true}, {"granted", false}, {"reason", "not_assigned_here"}});
	const auto own = options_.target_credentials.find(options_.store->target_of(attempt));
	auto answer = options_.control->attempt(AttemptCall::Claim, own == options_.target_credentials.end() ? options_.exchange_credential : own->second, body);
	const auto told = answer.status == 200 ? object_of(answer.body) : std::nullopt;
	if (told && flag(*told, "granted")) options_.store->claimed(attempt, text(*told, "key", kMaxSecret));
	return answer;
}

ControlAnswer Desk::report(const std::string& key, const std::string& body) {
	const auto ask = object_of(body);
	if (!ask) return error(400, "invalid_body");
	if (!options_.store->holds(text(*ask, "attemptId", kMaxName), key)) return error(401, "unauthorized");
	return options_.control->attempt(AttemptCall::Report, key, body);
}

ControlAnswer Desk::finish(const std::string& key, const std::string& body) {
	const auto ask = object_of(body);
	if (!ask) return error(400, "invalid_body");
	const auto attempt = text(*ask, "attemptId", kMaxName);
	//預かる物は後で自分の名前で届けるので、実行権を渡した相手の物だけを預かる
	const bool with_key = options_.store->holds(attempt, key);
	if (!with_key && !options_.store->claimed_with(attempt, key)) return error(401, "unauthorized");
	if (!options_.store->keep(attempt, body)) return said(200, Json{{"ok", true}, {"status", "rejected"}, {"reason", "different_result"}});
	//鍵の無い相手の物は、作り直した後と同じく、ワーカーの名前で届ける
	auto answer = with_key ? options_.control->attempt(AttemptCall::Finish, key, body) : options_.control->recover(body);
	if (answer.status == 200) {
		options_.store->delivered(attempt);
		return answer;
	}
	if (is_final(answer.status)) {
		options_.store->rejected(attempt, "HTTP " + std::to_string(answer.status));
		return answer;
	}
	//管制が受け取ったと確かめるまで、ここから届け続ける。ランナーは終わってよい
	return said(202, Json{{"ok", true}, {"status", "kept"}, {"reason", nullptr}});
}

ControlAnswer Desk::harness(const std::string& body) const {
	const auto batch = harness_events::parse_batch(body);
	if (!batch.value) return said(400, Json{{"error", "invalid_body"}, {"detail", batch.error}});
	//ほかのワーカーの記録は運ばない。環境・実行・工程・試行は、管制が割当と照らす
	if (batch.value->worker_id != options_.worker) return error(403, "wrong_worker");
	return options_.control->put(chain::RelayCall::Harness, lapilli::json::stringify(batch.value->body));
}

bool Desk::deliver() {
	try {
		for (const auto& result : options_.store->undelivered()) {
			const auto answer = options_.control->recover(result.body);
			if (answer.status == 200) {
				options_.store->delivered(result.attempt_id);
				if (options_.log) options_.log("a kept result was delivered");
			} else if (is_final(answer.status)) {
				options_.store->rejected(result.attempt_id, "HTTP " + std::to_string(answer.status));
				if (options_.log) options_.log("a kept result was refused: HTTP " + std::to_string(answer.status));
			} else {
				return false;
			}
		}
		return true;
	} catch (const std::exception& failed) {
		if (options_.log) options_.log(std::string("the kept results cannot be delivered: ") + failed.what());
		return false;
	}
}

Json Desk::status() {
	const auto counts = options_.store->counts();
	return Json{{"ok", true}, {"contract", kDoorContract}, {"worker", options_.worker}, {"version", options_.version}, {"control", Json{{"connected", options_.control->connected()}, {"route", options_.control->route()}}},
		{"results", Json{{"undelivered", counts.undelivered}, {"rejected", counts.rejected}}}, {"runs", Json{{"open", counts.running}, {"unsure", counts.unsure}}}};
}

} // namespace concordia::worker
