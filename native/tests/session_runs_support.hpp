// Domain: session-runs
// 台帳のテスト (session_runs_flow・session_runs_restore) で使う偽物: 起動口 (提供元)・起動役 (Nexus)・ランナー・製品。
// どれも口の関数を直に呼ぶ。クラウドのセッションもプロセスも作らない。
// Thread-safety: thread-compatible (同時に呼ぶ試験は、台帳の口だけを糸から呼ぶ)
#pragma once
#include "http/session_run_routes.hpp"
#include "nexus_inbound_support.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/test/check.hpp>

#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace concordia::test {

inline constexpr std::int64_t kRunStart = 1798491600000;	//2026-12-29 06:00 (日本時間)
inline constexpr std::int64_t kRunMinute = 60'000;
inline const std::string kRunSecret = "test-only-secret-0123456789abcdef-xyz";
inline const std::string kDefinition(64, 'a');
inline const std::string kExecutableSha(64, 'b');

inline Json merged(Json base, const Json& more) {
	base.update(more);
	return base;
}

inline Json capture_operation(const Json& more = Json::object()) {
	return merged(Json{{"service", "ergo-studio"}, {"operation", "capture"}, {"kind", "one-shot"}, {"profiles", Json::array({"cpu", "small"})}, {"targets", Json::array({"claude-a", "claude-b"})},
					  {"inputKeys", Json::array({"date", "frame"})}, {"requires", Json{{"executableSha256", kExecutableSha}, {"vulkan", "cpu"}}}, {"timeLimitSec", 1200}, {"cleanupSec", 60},
					  {"automatic", true}, {"effects", Json::array()},
					  {"eligibility", Json{{"repositoryBytes", 1000}, {"standardEnvironment", true}, {"largeDependencyClone", false}, {"heavyWork", false}, {"needsLlm", false}, {"capture", true}}}},
		more);
}
inline Json workflow_form(const Json& more = Json::object()) {
	const Json service = capture_operation(Json{{"operation", "serve"}, {"kind", "service"}});
	const Json risky = capture_operation(Json{{"operation", "publish"}, {"automatic", false}, {"effects", Json::array({"publish"})}});
	return merged(Json{{"schemaVersion", 1}, {"id", "studio-shot"}, {"name", "Studio の撮影"}, {"version", "3"}, {"definitionHash", kDefinition}, {"contract", "personal"}, {"ownerWork", true},
					  {"operations", Json::array({capture_operation(), service, risky})}, {"limits", Json{{"maxConcurrent", 3}, {"maxPerDay", 10}, {"maxConsecutiveFailures", 5}}}},
		more);
}

//Windows の試験の置き場 (/tmp/…) にはドライブが無く、絶対パスと認められない
inline std::filesystem::path rooted(const std::string& dir) { return std::filesystem::absolute(dir); }

//Cc の側: 口・台帳・拠点。DB の外の控えは別のフォルダに置く
struct RunWorld {
	InboundSites net{kRunStart};
	TempDb data;
	TempDb outside;
	std::unique_ptr<session_runs::Ledger> ledger;
	http::SessionRunRouteDeps deps;
	std::vector<std::string> logs;
	std::map<std::string, std::string> credentials;	//起動先ごとの、交換用の資格
	std::string secret = kRunSecret;
	std::atomic<int> starts = 0;	//製品を始めた回数
	int serial = 0;

	RunWorld() {
		deps.sites = &net.sites;
		deps.log = [this](const std::string& line) { logs.push_back(line); };
		open();
	}
	[[nodiscard]] std::filesystem::path epoch_path() const { return rooted(outside.dir) / "epoch.json"; }
	void open() {
		auto db = data.open();
		db.exec("PRAGMA synchronous=OFF");	//落ちたときの試験は、控えの方を書き換えて行う
		ledger = std::make_unique<session_runs::Ledger>(std::move(db),
			session_runs::Ledger::Options{org::Clock{[this] { return net.now; }, [this] { return "00000000-0000-4000-8000-" + std::to_string(100000000000 + ++serial); }}, lapilli::crypto::random_bytes,
				secret, epoch_path()});
		deps.ledger = ledger.get();
	}
	void close() {
		deps.ledger = nullptr;
		ledger.reset();
	}

	Answer send(lapilli::http::ServerRequest request, const http::RequestContext& who = {}) { return answer_of(http::handle_session_runs(deps, request, who)); }
	Answer call(const std::string& method, const std::string& path, const Json& body = nullptr, const http::RequestContext& who = {}) {
		return send(InboundSites::request(method, path, body.is_null() ? "" : body.dump()), who);
	}
	Answer human(const std::string& path, const Json& body = nullptr) { return call("POST", "/v1/admin/session-runs/" + path, body, InboundSites::admin()); }
	Answer site(const std::string& id, const std::string& method, const std::string& path, const Json& body = nullptr) {
		return send(net.signed_request(id, method, "/v1/nexus/session-runs" + path, body.is_null() ? "" : body.dump()));
	}

	void add_target(const std::string& id, const std::string& site_id = "site-a") {
		const auto made = human("targets", Json{{"schemaVersion", 1}, {"id", id}, {"provider", "claude-cloud"}, {"environmentId", "env-" + id}, {"launcherSite", site_id}});
		LAPILLI_CHECK_EQ(made.status, 200);
		credentials[id] = made.body.at("exchangeCredential").get<std::string>();
		LAPILLI_CHECK_EQ(human("targets/" + id + "/state", Json{{"verified", true}}).status, 200);
	}
	//起動先 2 つと、撮影と常駐サービスのワークフロー
	void ready(const Json& workflow = workflow_form()) {
		add_target("claude-a");
		add_target("claude-b", "site-b");
		const auto made = human("workflows", workflow);
		if (made.status != 200) throw lapilli::test::Failure(made.body.dump());
	}
	std::string epoch() { return call("GET", "/v1/session-runs/ledger").body.at("ledgerEpoch").get<std::string>(); }
	Json order(const std::string& key, const Json& more = Json::object()) {
		return merged(Json{{"schemaVersion", 1}, {"idempotencyKey", key}, {"ledgerEpoch", epoch()}, {"requester", "owner"},
						  {"workflow", Json{{"id", "studio-shot"}, {"version", "3"}, {"definitionHash", kDefinition}}}, {"service", "ergo-studio"}, {"operation", "capture"}, {"profile", "cpu"},
						  {"target", "claude-a"}, {"input", Json{{"date", key}}}},
			more);
	}
	Answer submit(const Json& body) { return call("POST", "/v1/session-runs", body); }
	Json run(const std::string& id) { return call("GET", "/v1/session-runs/requests/" + id).body.at("run"); }
	std::string state(const std::string& id) { return run(id).at("state").get<std::string>(); }
	Json reserved(const std::string& site_id = "site-a") { return site(site_id, "GET", "").body.at("reserved"); }
	Json admin_view() { return call("GET", "/v1/admin/session-runs", nullptr, InboundSites::admin()).body; }
	//DB に入っている全部の値
	std::string database_bytes() const {
		std::ifstream in(data.dir + "/cc.db", std::ios::binary);
		std::stringstream text;
		text << in.rdbuf();
		return text.str();
	}
};

//起動口。呼ばれるたびに新しいセッションを作る (提供元には重複を断る鍵が無い)
struct FakeProvider {
	int calls = 0;
	int sessions_per_call = 1;
	std::vector<std::string> sessions;	//セッションに渡った試行の番号
	std::string create(const std::string& attempt_id) {
		++calls;
		for (int i = 0; i < sessions_per_call; ++i) sessions.push_back(attempt_id);
		return "remote-" + std::to_string(calls);
	}
};

//起動役。前に何をしたかを覚えない。守るのは台帳の側
struct FakeLauncher {
	RunWorld& world;
	FakeProvider& provider;
	std::string site_id = "site-a";
	bool lose_response = false;	//起動口の応答を失う

	static Json ask_of(const Json& row) {
		return Json{{"schemaVersion", 1}, {"attemptId", row.at("attemptId")}, {"ledgerEpoch", row.at("ledgerEpoch")}, {"workflowVersion", row.at("workflowVersion")}, {"service", row.at("service")},
			{"operation", row.at("operation")}, {"profile", row.at("profile")}, {"target", row.at("target")}, {"requestHash", row.at("requestHash")}};
	}
	//許されたら空、断られたら理由
	std::string launch(const Json& ask) {
		const auto answer = world.site(site_id, "POST", "/launch", ask);
		LAPILLI_CHECK_EQ(answer.status, 200);
		if (!answer.body.at("granted").get<bool>()) return answer.body.at("reason").get<std::string>();
		const auto remote = provider.create(ask.at("attemptId").get<std::string>());
		Json receipt{{"schemaVersion", 1}, {"attemptId", ask.at("attemptId")}, {"result", lose_response ? "unknown" : "accepted"}};
		if (!lose_response) receipt["remoteId"] = remote;
		LAPILLI_CHECK(world.site(site_id, "POST", "/receipt", receipt).body.at("recorded").get<bool>());
		return "";
	}
	void tick() {
		for (const auto& row : world.reserved(site_id)) (void)launch(ask_of(row));
	}
};

//ランナー。許可が返ったときだけ製品を始める
struct FakeRunner {
	RunWorld& world;
	std::string attempt_id;
	std::string target = "claude-a";
	std::string nonce = lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(32));
	std::string key{};
	Json work{};
	bool started = false;
	int sequence = 0;

	[[nodiscard]] Json claim_body(const Json& more = Json::object()) const {
		return merged(Json{{"schemaVersion", 1}, {"contractVersion", "cc-session-run/1"}, {"attemptId", attempt_id}, {"ledgerEpoch", attempt_id.substr(0, attempt_id.find('.'))}, {"nonce", nonce},
						  {"describe", Json{{"executableSha256", kExecutableSha}, {"vulkan", "cpu"}, {"os", "linux"}}}},
			more);
	}
	Answer send_claim(const Json& body) {
		auto request = InboundSites::request("POST", "/v1/session-runs/attempts/claim", body.dump());
		request.headers.emplace_back(std::string(http::kExchangeCredentialHeader), world.credentials.at(target));
		return world.send(std::move(request));
	}
	//許されたら空、断られたら理由
	std::string claim(const Json& more = Json::object(), bool lose_response = false) {
		const auto answer = send_claim(claim_body(more));
		if (lose_response) return "lost";
		if (answer.status != 200) return answer.error();
		if (!answer.body.at("granted").get<bool>()) return answer.body.at("reason").get<std::string>();
		key = answer.body.at("key").get<std::string>();
		work = answer.body.at("work");
		if (!started) {
			started = true;
			++world.starts;
		}
		return "";
	}
	Answer keyed(const std::string& path, const Json& body) {
		auto request = InboundSites::request("POST", "/v1/session-runs/attempts/" + path, body.dump());
		request.headers.emplace_back("authorization", "Bearer " + key);
		return world.send(std::move(request));
	}
	[[nodiscard]] std::string now() const { return shared::format_iso_ms(world.net.now); }
	Answer report(const Json& more = Json::object()) {
		return keyed("report", merged(Json{{"schemaVersion", 1}, {"attemptId", attempt_id}, {"sequence", ++sequence}, {"observedAt", now()},
										  {"product", Json{{"state", "ready"}, {"pid", 4242}, {"startedAt", shared::format_iso_ms(kRunStart)}}}},
								   more));
	}
	[[nodiscard]] Json finish_body(const Json& more = Json::object()) const {
		return merged(Json{{"schemaVersion", 1}, {"attemptId", attempt_id}, {"outcome", "succeeded"}, {"productStarted", true}, {"exitCode", 0}, {"cleanup", Json{{"state", "clean"}, {"remaining", 0}}},
						  {"finishedAt", shared::format_iso_ms(kRunStart + kRunMinute)}},
			more);
	}
	Answer finish(const Json& more = Json::object()) { return keyed("finish", finish_body(more)); }
	std::string finish_status(const Json& more = Json::object()) {
		const auto answer = finish(more);
		return answer.status == 200 ? answer.body.at("status").get<std::string>() : answer.error();
	}
};

} // namespace concordia::test
