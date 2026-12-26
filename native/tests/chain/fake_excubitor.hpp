// Domain: service-chain
// 試験の相手: Excubitor の Describe・Execute・ReadChain を、本物の接続の上で台本どおりに答える。鍵は試験のたびに作る使い捨て。
#pragma once
#include "ana/contract/catalog.hpp"
#include "chain/execute.hpp"
#include "chain/identity.hpp"
#include "chain/json_bridge.hpp"
#include "chain/service_link.hpp"
#include "shared/text.hpp"

#include <celeritas/node.hpp>
#include <portus/cbor.hpp>
#include <portus/chain_message.hpp>

#include <lapilli/test/check.hpp>

#include <openssl/evp.h>
#include <openssl/pem.h>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace concordia::test {

using lapilli::Json;

inline constexpr const char* kTestAuth = "test-service-credential";
//必ず起きることを待つ上限。来なければ不具合
inline constexpr std::chrono::seconds kUntilItComes{60};

//使い捨ての秘密鍵 (PEM)
inline std::string new_key(const char* type = "EC") {
	EVP_PKEY* key = std::string(type) == "EC" ? EVP_EC_gen("P-256") : EVP_PKEY_Q_keygen(nullptr, nullptr, type);
	BIO* bio = BIO_new(BIO_s_mem());
	PEM_write_bio_PrivateKey(bio, key, nullptr, nullptr, 0, nullptr, nullptr);
	char* data = nullptr;
	const long size = BIO_get_mem_data(bio, &data);
	std::string out(data, static_cast<std::size_t>(size));
	BIO_free(bio);
	EVP_PKEY_free(key);
	return out;
}
inline std::string fingerprint(const std::string& key_pem) {
	const auto identity = chain::make_identity(key_pem, "test");
	LAPILLI_CHECK(identity.has_value());
	return celeritas::public_key_sha256(identity->certificate_pem).value();
}

//Excubitor の宣言の見本 (service-control.md の値)
inline Json service_action(const std::string& subject, const std::string& done, std::int64_t timeout_ms, bool builds) {
	const auto field = [](const std::string& type) { return Json{{"type", type}, {"required", true}}; };
	const Json gives{{"action", {{"type", "enum"}, {"required", true}, {"values", {"restart", "start", "stop"}}}}, {"changed", field("bool")},
		{"code", field("id")}, {"running", field("bool")}};
	Json needs{{"code", field("id")}};
	if (builds) needs["build"] = Json{{"type", "enum"}, {"required", false}, {"values", {"auto", "never"}}};
	Json outcomes = Json::array();
	for (const auto& name : done < "unchanged" ? std::vector<std::string>{done, "unchanged"} : std::vector<std::string>{"unchanged", done}) {
		outcomes.push_back({{"name", name}, {"gives", gives}, {"touches", Json::array()}});
	}
	return Json{{"subject", subject}, {"version", "1.0.0"}, {"summary", "試験のための宣言"}, {"needs", needs}, {"outcomes", outcomes},
		{"errors", {{{"name", "child-failed"}, {"retryable", false}, {"effect", "partial"}, {"recovery", "manual"}}}}, {"events", Json::array()},
		{"exec",
			{{"mode", "job"}, {"effect", "write"}, {"dedupe", "durable"}, {"cancel", "none"}, {"waitMs", 100}, {"timeoutMs", timeout_ms}, {"heartbeatMs", 10000},
				{"retainMs", 3600000}, {"maxAttempts", 1}, {"via", "relay"}, {"report", "self"}}},
		{"auth", {{"actor", "service"}, {"scopes", {"service.control"}}, {"resource", {"code"}}, {"approval", "none"}}}, {"lifecycle", {{"state", "active"}}}};
}
inline Json excubitor_catalog(std::int64_t revision = 1) {
	return Json{{"schema", "1.0.0"}, {"service", "excubitor"}, {"revision", revision}, {"summary", "試験のための Excubitor"},
		{"answers",
			{service_action("service.restart", "restarted", 2400000, true), service_action("service.start", "started", 2400000, true),
				service_action("service.stop", "stopped", 90000, false)}},
		{"asks", Json::array()}, {"tells", Json::array()}, {"hears", Json::array()}, {"machines", Json::array()}, {"extensions", Json::object()}};
}

//Thread-safety: thread-safe。台本 (公開の関数) は open の前に入れる
class FakeExcubitor {
public:
	//Execute をどう扱うか
	struct Plan {
		std::optional<celeritas::Refusal> refuse;
		bool silent = false;	//受け付けるが、答えない
		bool lose = false;	//受け付けず、答えもしない
	};
	std::function<Plan(const Json& params, int nth)> on_execute = [](const Json&, int) { return Plan{}; };
	std::string own_key = new_key();
	std::string caller_key = new_key();
	std::string local_name = "cc-test-" + shared::random_uuid();
	std::string accepted_auth = kTestAuth;

	FakeExcubitor() { declare(excubitor_catalog()); }
	~FakeExcubitor() { close(); }
	FakeExcubitor(const FakeExcubitor&) = delete;
	FakeExcubitor& operator=(const FakeExcubitor&) = delete;

	void declare(Json catalog) {
		const std::lock_guard lock(mutex_);
		const auto parsed = ana::parse_catalog(catalog);
		if (!parsed) throw std::runtime_error(parsed.error().text());
		decl_rev_ = parsed->decl_rev;
		catalog_ = std::move(catalog);
	}
	void open() {
		auto identity = chain::make_identity(own_key, "excubitor");
		celeritas::NodeOptions options;
		options.service = "excubitor";
		options.identity = std::move(*identity);
		options.local_name = local_name;
		options.peer_check = [this, known = fingerprint(caller_key)](const celeritas::PeerKey& key) -> std::optional<std::string> {
			const std::lock_guard lock(mutex_);
			return accepting_ && key.sha256 == known ? std::optional<std::string>("concordia") : std::nullopt;
		};
		options.verify = [this](const celeritas::Credentials& credentials) -> std::optional<celeritas::Caller> {
			if (credentials.service_auth != accepted_auth) return std::nullopt;
			return celeritas::Caller{.service = credentials.connected_service, .subject = {}};
		};
		const auto operation = [this](std::uint16_t number, std::uint16_t version, celeritas::ContractErrors errors, auto handle) {
			return celeritas::Operation{.number = number,
				.contract_versions = {version},
				.errors = errors,
				.handle = [this, handle](celeritas::Request&& request, celeritas::Reply reply) { (this->*handle)(request, reply); },
				.runs_on = celeritas::RunsOn::Worker};
		};
		constexpr celeritas::ContractErrors kOperations{.version_unsupported = 0x0301, .unauthenticated = 0x0302, .busy = 0x0311, .unavailable = 0x0312};
		constexpr celeritas::ContractErrors kChain{.version_unsupported = 0x0401, .unauthenticated = 0x0402, .busy = 0x040a, .unavailable = 0x040b};
		options.operations = {operation(chain::kDescribe, 2, kOperations, &FakeExcubitor::describe),
			operation(chain::kExecute, 2, kOperations, &FakeExcubitor::execute), operation(portus::kReadChainOperation, 1, kChain, &FakeExcubitor::read)};
		auto started = celeritas::Node::start(std::move(options));
		if (!started.node) throw std::runtime_error("fake excubitor: " + std::string(celeritas::to_string(started.error)) + " " + started.detail);
		node_ = std::move(started.node);
	}
	void close() {
		if (node_) node_->stop();
		node_.reset();
	}
	//張ってある接続を切り、また受け付ける
	void cut() {
		{
			const std::lock_guard lock(mutex_);
			accepting_ = false;
		}
		node_->recheck_peers();
		const std::lock_guard lock(mutex_);
		accepting_ = true;
	}

	//受け取った Execute の params (来るまで待つ)
	Json order(std::size_t index) {
		std::unique_lock lock(mutex_);
		LAPILLI_CHECK(changed_.wait_for(lock, kUntilItComes, [&] { return orders_.size() > index; }));
		return orders_[index];
	}
	std::size_t orders() {
		const std::lock_guard lock(mutex_);
		return orders_.size();
	}
	int reads() {
		const std::lock_guard lock(mutex_);
		return reads_;
	}
	void wait_for_reads(int count) {
		std::unique_lock lock(mutex_);
		LAPILLI_CHECK(changed_.wait_for(lock, kUntilItComes, [&] { return reads_ >= count; }));
	}

	//単位を 1 つ終わらせる
	void unit(const Json& order, const std::string& name, portus::UnitStatus status = portus::UnitStatus::succeeded, const std::string& kind = {},
		const std::string& output = {}) {
		change(order, [&](Chain& chain) {
			portus::ChainUnit row;
			row.unit = chain.envelope.call + "." + std::to_string(chain.envelope.trace.size());
			row.name = name;
			row.status = status;
			row.started_at_ms = 1000;
			row.finished_at_ms = 2000;
			row.effect = kind.empty() ? portus::UnitEffect::none : portus::UnitEffect::partial;
			if (!kind.empty()) row.error = portus::ChainProblem{kind, false, {}};
			if (!output.empty()) row.result = portus::Json::object({{"outputTail", output}});
			row.seq = ++chain.envelope.seq;
			chain.envelope.trace.push_back(std::move(row));
		});
	}
	void succeed(const Json& order, const std::string& outcome, bool running = true, const std::string& kick = {}) {
		end(order, portus::UnitStatus::succeeded, portus::UnitEffect::committed,
			Json{{"outcome", outcome}, {"refs", {{"code", order["args"]["code"]}, {"changed", outcome != "unchanged"}, {"running", running}}},
				{"entities", Json::array()}},
			kick);
	}
	void fail(const Json& order, portus::UnitEffect effect = portus::UnitEffect::partial, const std::string& kind = "child-failed", bool retryable = false) {
		end(order, portus::UnitStatus::failed, effect, Json{{"error", {{"kind", kind}, {"retryable", retryable}}}}, {});
	}

private:
	struct Chain {
		portus::ChainEnvelope envelope;
		std::uint64_t sent = 0;
		std::optional<celeritas::Reply> to;
		Json order;
	};
	static std::string key_of(const Json& ctx) { return ctx["chain"].get<std::string>() + "/" + ctx["call"].get<std::string>(); }
	static std::string bytes(const Json& value) { return portus::cbor_encode(chain::to_portus(value)).bytes.value(); }

	void describe(const celeritas::Request&, const celeritas::Reply& reply) {
		const std::lock_guard lock(mutex_);
		reply.finish(bytes(Json{{"data", {{"catalog", catalog_}, {"declRev", decl_rev_}}}}));
	}
	void execute(const celeritas::Request& request, const celeritas::Reply& reply) {
		const auto params = chain::from_portus(request.params);
		std::unique_lock lock(mutex_);
		const auto plan = params["target"]["pin"]["declRev"] == decl_rev_ ? on_execute(params, static_cast<int>(orders_.size()))
																		   : Plan{.refuse = celeritas::Refusal{.code = 0x0307}};
		orders_.push_back(params);
		if (plan.refuse || plan.lose) {
			if (plan.refuse) reply.refuse(*plan.refuse);
			else held_.push_back(reply);
			lock.unlock();
			changed_.notify_all();
			return;
		}
		auto& chain = chains_[key_of(params["ctx"])];
		chain.order = params;
		chain.envelope.chain = params["ctx"]["chain"].get<std::string>();
		chain.envelope.call = params["ctx"]["call"].get<std::string>();
		portus::ChainUnit root;
		root.unit = chain.envelope.call;
		root.name = params["target"]["pin"]["subject"] == "service.stop" ? "service-stop" : "service-start";
		root.status = portus::UnitStatus::running;
		root.started_at_ms = 1000;
		root.seq = chain.envelope.seq = 1;
		chain.envelope.trace.push_back(root);
		chain.envelope.data = chain::to_portus(Json{{"snapshot", snapshot(chain, "running", "none")}});
		if (plan.silent) held_.push_back(reply);
		else answer(chain, reply);
		lock.unlock();
		changed_.notify_all();
	}
	void read(const celeritas::Request& request, const celeritas::Reply& reply) {
		const auto parsed = portus::parse_read_chain(request.params);
		{
			const std::lock_guard lock(mutex_);
			++reads_;
			const auto found = chains_.find(parsed.value->chain + "/" + parsed.value->call);
			if (found == chains_.end()) reply.refuse({.code = 0x0407});
			else answer(found->second, reply);
		}
		changed_.notify_all();
	}
	//今の封筒で答え、続きをこの要求へ送る (錠の中)
	void answer(Chain& chain, const celeritas::Reply& reply) {
		const auto body = portus::cbor_encode(portus::to_json(sorted(chain.envelope))).bytes.value();
		chain.sent = chain.envelope.seq;
		if (chain.envelope.state != portus::ChainState::pending) {
			reply.finish(body);
			return;
		}
		chain.to = reply;
		reply.pending(body, [this, key = chain.envelope.chain + "/" + chain.envelope.call]() -> std::optional<celeritas::Push> {
			const std::lock_guard lock(mutex_);
			auto& now = chains_.at(key);
			if (now.sent == now.envelope.seq) return std::nullopt;
			auto envelope = sorted(now.envelope);
			std::erase_if(envelope.trace, [&now](const portus::ChainUnit& row) { return row.seq <= now.sent; });
			now.sent = now.envelope.seq;
			return celeritas::Push{.body = portus::cbor_encode(portus::to_json(envelope)).bytes.value(), .last = envelope.state != portus::ChainState::pending};
		});
	}
	static portus::ChainEnvelope sorted(portus::ChainEnvelope envelope) {
		std::ranges::sort(envelope.trace, {}, &portus::ChainUnit::seq);
		return envelope;
	}
	static Json snapshot(const Chain& chain, const std::string& status, const std::string& effect) {
		return Json{{"execution", "e-" + chain.envelope.call}, {"status", status}, {"seq", chain.envelope.trace.front().seq},
			{"observedAt", "2026-12-26T00:00:00.000Z"}, {"effect", effect}, {"cancelPending", false}};
	}
	void change(const Json& order, const std::function<void(Chain&)>& act) {
		std::optional<celeritas::Reply> to;
		{
			const std::lock_guard lock(mutex_);
			auto& chain = chains_.at(key_of(order["ctx"]));
			act(chain);
			to = chain.to;
		}
		if (to) to->wake();
	}
	void end(const Json& order, portus::UnitStatus status, portus::UnitEffect effect, const Json& result, const std::string& kick) {
		change(order, [&](Chain& chain) {
			auto& root = chain.envelope.trace.front();
			root.status = status;
			root.finished_at_ms = 3000;
			root.effect = effect;
			if (status != portus::UnitStatus::succeeded) root.error = portus::ChainProblem{result["error"]["kind"].get<std::string>(), result["error"]["retryable"].get<bool>(), {}};
			root.seq = ++chain.envelope.seq;
			chain.envelope.state = portus::chain_state_of(status);
			auto shot = snapshot(chain, portus::to_string(status), portus::to_string(effect));
			shot["resultId"] = "r-1";
			Json full{{"id", "r-1"}, {"origin", {{"by", "kick"}, {"kick", kick.empty() ? order["target"]["kick"] : Json(kick)}}}, {"attempt", 1},
				{"status", portus::to_string(status)}, {"startedAt", "2026-12-26T00:00:00.000Z"}, {"finishedAt", "2026-12-26T00:00:03.000Z"},
				{"effect", portus::to_string(effect)}};
			for (const auto& [key, value] : result.items()) full[key] = value;
			chain.envelope.data = chain::to_portus(Json{{"snapshot", shot}, {"result", full}});
		});
	}

	std::mutex mutex_;
	std::condition_variable changed_;
	bool accepting_ = true;
	Json catalog_;
	std::string decl_rev_;
	std::vector<Json> orders_;
	int reads_ = 0;
	std::map<std::string, Chain> chains_;
	std::vector<celeritas::Reply> held_;	//答えずに持っておく
	std::unique_ptr<celeritas::Node> node_;
};

//Concordia の側の設定 (試験の鍵で fake につなぐ)
inline chain::LinkConfig link_to(const FakeExcubitor& fake) {
	chain::LinkConfig config;
	config.private_key_pem = fake.caller_key;
	config.tenant = "test-tenant";
	config.excubitor_keys = {fingerprint(fake.own_key)};
	config.excubitor_local_name = fake.local_name;
	return config;
}

} // namespace concordia::test
