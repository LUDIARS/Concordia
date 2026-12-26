// Domain: service-chain
// ほかのサービスから委託を受ける口 (spec/interface/delegation-service.md) を、本物の接続の上で呼ぶ。相手の確かめ方は Cernere の一覧と資格だけ。
#include "chain/json_bridge.hpp"
#include "chain/runtime.hpp"
#include "delegation_fixture.hpp"
#include "fake_cernere.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

using namespace concordia;
using namespace concordia::chain;
using lapilli::Json;

namespace {

constexpr std::chrono::seconds kUntilItComes{60};

std::uint16_t number(DelegationError error) { return std::to_underlying(error); }

//Concordia を呼ぶサービス
class Calling {
public:
	std::string key = test::new_key();

	Calling(std::string service, test::FakeCernere& cernere) : service_(std::move(service)), cernere_(cernere) { cernere_.enroll(service_, key); }
	void open(const std::string& concordia_key, const std::string& local_name) {
		celeritas::NodeOptions options;
		options.service = service_;
		options.identity = test::identity_of(key);
		options.local = false;
		options.peer_check = [known = test::fingerprint(concordia_key)](const celeritas::PeerKey& seen) {
			return seen.sha256 == known ? std::optional<std::string>(kSelfService) : std::nullopt;
		};
		auto started = celeritas::Node::start(std::move(options));
		if (!started.node) throw std::runtime_error("calling service: " + started.detail);
		node_ = std::move(started.node);
		peer_.emplace(node_->peer({.service = kSelfService, .local_name = local_name, .url = {}}));
		auth = cernere_.service_token(service_, key, kSelfService);
	}
	celeritas::Answer call(std::uint16_t operation, const Json& params, const std::string& subject = {}) {
		return peer_->call(outgoing(operation, params, subject), std::chrono::seconds(20));
	}
	Json ok(std::uint16_t operation, const Json& params) {
		const auto answer = call(operation, params);
		LAPILLI_CHECK(answer.body.has_value());
		return from_portus(*answer.body);
	}
	std::uint16_t refused(std::uint16_t operation, const Json& params) {
		const auto answer = call(operation, params);
		LAPILLI_CHECK(answer.refused.has_value());
		LAPILLI_CHECK_EQ(answer.refused->retryable, answer.refused->code == number(DelegationError::busy) || answer.refused->code == number(DelegationError::unavailable));
		return answer.refused->code;
	}

	//見守りの封筒を順に受け取る
	struct Watching {
		std::mutex mutex;
		std::condition_variable came;
		std::deque<portus::ChainEnvelope> envelopes;
		std::optional<celeritas::Refused> refused;
		bool lost = false;

		portus::ChainEnvelope next() {
			std::unique_lock lock(mutex);
			LAPILLI_CHECK(came.wait_for(lock, kUntilItComes, [&] { return !envelopes.empty(); }));
			auto out = envelopes.front();
			envelopes.pop_front();
			return out;
		}
	};
	std::shared_ptr<Watching> watch(const std::string& id, const std::string& chain = shared::random_uuid(), int unit_limit = 31) {
		auto out = std::make_shared<Watching>();
		const auto take = [out](const portus::Json& body) {
			auto parsed = portus::parse_chain_envelope(body);
			const std::lock_guard lock(out->mutex);
			if (!parsed.value) return celeritas::Next::Broken;
			const bool pending = parsed.value->state == portus::ChainState::pending;
			out->envelopes.push_back(std::move(*parsed.value));
			out->came.notify_all();
			return pending ? celeritas::Next::Pending : celeritas::Next::Finished;
		};
		celeritas::Events events;
		events.response = take;
		events.push = take;
		events.error = [out](const celeritas::Refused& refusal) {
			const std::lock_guard lock(out->mutex);
			out->refused = refusal;
			out->came.notify_all();
		};
		events.lost = [out](celeritas::Lost, const std::string&) {
			const std::lock_guard lock(out->mutex);
			out->lost = true;
			out->came.notify_all();
		};
		peer_->send(outgoing(kDelegationWatch, Json{{"ctx", {{"chain", chain}, {"call", "1.2"}, {"unitLimit", unit_limit}, {"waitMs", 100}}}, {"id", id}}, {}),
			std::chrono::seconds(20), std::move(events));
		return out;
	}
	std::string auth;

private:
	celeritas::Outgoing outgoing(std::uint16_t operation, const Json& params, const std::string& subject) const {
		return {.operation = operation, .contract_version = kDelegationVersion, .service_auth = auth, .subject_auth = subject,
			.params = portus::cbor_encode(to_portus(params)).bytes.value()};
	}
	std::string service_;
	test::FakeCernere& cernere_;
	std::unique_ptr<celeritas::Node> node_;
	std::optional<celeritas::Peer> peer_;
};

struct World {
	test::FakeCernere cernere;
	std::string concordia_key = test::new_key();
	std::string local_name = "cc-test-" + shared::random_uuid();
	Calling actio{"actio", cernere};
	Calling praeforma{"praeforma", cernere};
	test::DelegationWorld desk;
	std::unique_ptr<Runtime> runtime;

	explicit World(bool attached = true) {
		cernere.enroll(kSelfService, concordia_key);
		cernere.allow("actio", kSelfService);
		cernere.allow("praeforma", kSelfService);
		cernere.grant("actio", {kDelegationReadScope, kDelegationWriteScope});
		cernere.grant("praeforma", {kDelegationReadScope});
		cernere.open();
		start();
		if (attached) attach();
		for (auto* caller : {&actio, &praeforma}) {
			//一覧が届くまでは、つながらない
			caller->open(concordia_key, local_name);
			const auto until = std::chrono::steady_clock::now() + kUntilItComes;
			while (!caller->call(kDelegationRead, Json::object()).refused) {
				LAPILLI_CHECK(std::chrono::steady_clock::now() < until);
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			}
		}
	}
	~World() { runtime->stop(); }
	void start() {
		LinkConfig config;
		config.private_key_pem = concordia_key;
		config.client_id = "id";
		config.client_secret = "secret";
		config.tenant = "test-tenant";
		config.cernere_keys = {test::fingerprint(cernere.own_key)};
		config.cernere.local_name = cernere.local_name;
		config.delegation = true;
		config.own_local_name = local_name;
		auto started = Runtime::start(config, lapilli::sqlite::Database::open(":memory:", {.create = true}), {}, {});
		if (!started) throw std::runtime_error(started.error());
		runtime = std::move(*started);
	}
	void attach() {
		desk.changed = [this](const delegation::Delegation& item) { runtime->delegations()->changed(item); };
		runtime->delegations()->attach(*desk.desk);
	}
	static Json request(const std::string& key = "k-1") {
		return Json{{"requestKey", key}, {"project", "actio"}, {"title", "棚を直す"}, {"body", "棚の並びを直してください。\n終わったら PR を出す。"}, {"reference", "actio:execution:1"}};
	}
	std::string submit(const std::string& key = "k-1") { return actio.ok(kDelegationSubmit, request(key))["delegation"]["id"].get<std::string>(); }
};

std::string state_in(const portus::ChainEnvelope& envelope) { return from_portus(envelope.data.value())["delegation"]["state"].get<std::string>(); }

} // namespace

LAPILLI_TEST("委託を頼み、送り直しても一つで、番号で読める") {
	World world;
	const auto first = world.actio.ok(kDelegationSubmit, World::request());
	LAPILLI_CHECK(first["created"] == Json(true));
	const auto& item = first["delegation"];
	LAPILLI_CHECK_EQ(item["state"], Json("awaiting-approval"));
	LAPILLI_CHECK(item["final"] == Json(false) && item["project"] == Json("Ac") && item["requestKey"] == Json("k-1") && item["result"].is_null());
	//本文は返さない
	LAPILLI_CHECK(!item.contains("body"));
	const auto again = world.actio.ok(kDelegationSubmit, World::request());
	LAPILLI_CHECK(again["created"] == Json(false) && again["delegation"] == item);
	//前の口の番号など、形の違う番号が混ざっても、ほかの番号は読める
	const auto read = world.actio.ok(kDelegationRead, Json{{"ids", {"dlg_none", "前の 番号/1", item["id"]}}});
	LAPILLI_CHECK(read["delegations"] == Json::array({item}) && read["missing"] == Json::array({"dlg_none", "前の 番号/1"}));
	//ほかのサービスには見えない
	LAPILLI_CHECK(world.praeforma.ok(kDelegationRead, Json{{"ids", {item["id"]}}})["missing"] == Json::array({item["id"]}));
	const auto taken = world.actio.ok(kDelegationWithdraw, Json{{"id", item["id"]}, {"reason", "要らなくなった"}});
	LAPILLI_CHECK(taken["withdrawn"] == Json(true) && taken["delegation"]["state"] == Json("withdrawn"));
}

LAPILLI_TEST("合わない要求は、決めた番号で断る") {
	World world;
	const auto with = [](const char* name, const Json& value) {
		auto out = World::request();
		if (value.is_null()) out.erase(name);
		else out[name] = value;
		return out;
	};
	for (const auto& bad : {with("requestKey", nullptr), with("requestKey", ""), with("requestKey", std::string(201, 'k')), with("requestKey", "a\nb"), with("title", 3),
			 with("body", std::string(7001, 'b')), with("reference", ""), with("dataClass", "secret"), with("extra", 1), with("title", "  ")}) {
		LAPILLI_CHECK_EQ(world.actio.refused(kDelegationSubmit, bad), number(DelegationError::invalid_argument));
	}
	LAPILLI_CHECK_EQ(world.actio.refused(kDelegationSubmit, with("project", "nowhere")), number(DelegationError::project_unregistered));
	const auto id = world.submit();
	LAPILLI_CHECK_EQ(world.actio.refused(kDelegationSubmit, with("title", "別の題")), number(DelegationError::conflict));
	for (const auto& ids : {Json::array(), Json::array({id, id}), Json::array({1}), Json("x")}) {
		LAPILLI_CHECK_EQ(world.actio.refused(kDelegationRead, Json{{"ids", ids}}), number(DelegationError::invalid_argument));
	}
	LAPILLI_CHECK_EQ(world.actio.refused(kDelegationWithdraw, Json{{"id", "dlg_none"}}), number(DelegationError::not_found));
	const auto unknown = world.actio.watch("dlg_none");
	std::unique_lock lock(unknown->mutex);
	LAPILLI_CHECK(unknown->came.wait_for(lock, kUntilItComes, [&] { return unknown->refused.has_value(); }));
	LAPILLI_CHECK_EQ(unknown->refused->code, number(DelegationError::not_found));
}

LAPILLI_TEST("登録に無い権限、違う資格、利用者の証明の付いた要求は断る") {
	World world;
	//praeforma には読む権限だけがある
	LAPILLI_CHECK_EQ(world.praeforma.refused(kDelegationSubmit, World::request()), number(DelegationError::forbidden));
	LAPILLI_CHECK_EQ(world.praeforma.refused(kDelegationWithdraw, Json{{"id", "x"}}), number(DelegationError::forbidden));
	LAPILLI_CHECK_EQ(world.actio.call(kDelegationRead, Json{{"ids", {"x"}}}, "someone").refused->code, number(DelegationError::unauthenticated));
	//ほかのサービスの資格
	world.actio.auth = world.cernere.service_token("praeforma", world.praeforma.key, kSelfService);
	LAPILLI_CHECK_EQ(world.actio.refused(kDelegationRead, Json{{"ids", {"x"}}}), number(DelegationError::unauthenticated));
}

LAPILLI_TEST("委託が変わるたびに見守りへ届き、終わったら成功で終わる") {
	World world;
	const auto id = world.submit();
	const auto watching = world.actio.watch(id);
	const auto first = watching->next();
	LAPILLI_CHECK(first.state == portus::ChainState::pending && first.trace.size() == 1);
	LAPILLI_CHECK_EQ(state_in(first), std::string("awaiting-approval"));

	world.desk.approve(world.desk.proposal_of());
	const auto queued = watching->next();
	LAPILLI_CHECK_EQ(state_in(queued), std::string("queued"));
	const auto unit = std::ranges::find(queued.trace, "changed", &portus::ChainUnit::name);
	LAPILLI_CHECK(unit != queued.trace.end() && unit->key == "queued" && unit->status == portus::UnitStatus::succeeded);
	LAPILLI_CHECK_EQ(from_portus(unit->result.value())["delegation"]["state"], Json("queued"));

	const auto review = world.desk.claim().value();
	LAPILLI_CHECK_EQ(state_in(watching->next()), std::string("running"));
	//断られても、見守りとしては成功
	world.desk.verdict(review, federation::TaskVerdict::Reject, "範囲が広すぎる");
	const auto last = watching->next();
	LAPILLI_CHECK(last.state == portus::ChainState::succeeded);
	const auto item = from_portus(last.data.value())["delegation"];
	LAPILLI_CHECK(item["state"] == Json("rejected") && item["final"] == Json(true) && item["reason"] == Json("範囲が広すぎる"));
	//終わった委託は、すぐに終端で答える
	const auto late = world.actio.watch(id)->next();
	LAPILLI_CHECK(late.state == portus::ChainState::succeeded && late.trace.size() == 1 && state_in(late) == "rejected");
}

LAPILLI_TEST("足せる単位が無くても、終わりは届く") {
	World world;
	const auto id = world.submit();
	const auto watching = world.actio.watch(id, shared::random_uuid(), 1);
	watching->next();
	world.desk.approve(world.desk.proposal_of());
	world.actio.ok(kDelegationWithdraw, Json{{"id", id}});
	const auto last = watching->next();
	LAPILLI_CHECK(last.state == portus::ChainState::succeeded && state_in(last) == "withdrawn" && last.trace.size() == 1);
}

LAPILLI_TEST("見守りをやめても委託は続き、同じ委託を何度でも見守れる") {
	World world;
	const auto id = world.submit();
	const auto chain = shared::random_uuid();
	const auto watching = world.actio.watch(id, chain);
	watching->next();
	const auto other = world.actio.watch(id);
	other->next();
	const auto cancelled = world.actio.call(portus::kCancelChainOperation, Json{{"chain", chain}, {"call", "1.2"}, {"cancelId", shared::random_uuid()}, {"reason", "not-needed"}});
	LAPILLI_CHECK(cancelled.body.has_value());
	LAPILLI_CHECK(watching->next().state == portus::ChainState::cancelled);
	world.desk.approve(world.desk.proposal_of());
	LAPILLI_CHECK_EQ(state_in(other->next()), std::string("queued"));
	LAPILLI_CHECK_EQ(world.actio.ok(kDelegationRead, Json{{"ids", {id}}})["delegations"][0]["state"], Json("queued"));
}

LAPILLI_TEST("窓口ができるまでは、やり直してよいと断る") {
	World world(false);
	LAPILLI_CHECK_EQ(world.actio.refused(kDelegationSubmit, World::request()), number(DelegationError::unavailable));
	world.attach();
	LAPILLI_CHECK(!world.submit().empty());
}
