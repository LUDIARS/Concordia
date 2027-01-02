// Domain: event-feed
// 出来事の一覧の組み立て: 旗、元の 1 つが落ちても止まらないこと、Hub と Excubitor の重なり、拠点の報告が口まで届くこと。
#include "app/event_feed_runtime.hpp"
#include "control_cards/repository.hpp"
#include "control_cards/schema.hpp"
#include "hub_fixture.hpp"
#include "loops_support.hpp"
#include "nexus_inbound_support.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/test/check.hpp>

#include <algorithm>
#include <stdexcept>

using namespace concordia;
using namespace concordia::test;
using event_feed::Origin;

namespace {

struct World {
	InboundSites net{kNoon};
	hub::NullCardSink sink;
	hub::HubConfig hub_config;
	std::unique_ptr<hub::HubBoard> board;
	nexus::ObservationStore observations;
	service_status::StatusSnapshot services;
	std::vector<pr::LocalPr> prs;
	bool excubitor_down = false;
	bool revisor_down = false;
	std::vector<std::string> logs;
	http::RouteDeps deps;
	std::unique_ptr<app::EventFeedRuntime> runtime;

	World() {
		hub_config.services.push_back(hub::HubServiceConfig{.code = "actio", .name = "Actio", .base_url = "http://127.0.0.1:1", .token_env = std::nullopt, .token = std::string("x")});
		board = std::make_unique<hub::HubBoard>(hub_config, sink);
		auto db = net.files.open();
		control_cards::ensure_schema(db);
		services.stale_after_ms = static_cast<double>(kDay);
		services.sites.push_back({.id = "host", .name = "本社", .self = true, .connected = true});
		services.services.push_back({.site_id = "host", .code = "actio", .name = "Actio", .project = std::nullopt, .repository = std::nullopt, .state = service_status::Health::up, .checked_at = std::nullopt});
		app::EventFeedRuntimeDeps parts;
		parts.open_db = [this] { return net.files.open(); };
		parts.reviews = [this] {
			if (revisor_down) throw std::runtime_error("fetch failed");
			return prs;
		};
		parts.followed = {Origin::cards, Origin::loops};
		parts.now_ms = [this] { return net.now; };
		parts.log = [this](const std::string& line) { logs.push_back(line); };
		runtime = std::make_unique<app::EventFeedRuntime>(std::move(parts));
		deps.board = board.get();
		deps.hub_services = 1;
		deps.nexus.sites = &net.sites;
		deps.nexus.observations = &observations;
		deps.nexus.owners = net.owners;
		deps.nexus.now_ms = [this] { return net.now; };
		deps.federation_sites.disconnect_site = [](const std::string&) {};
		deps.service_status.read = [this] {
			if (excubitor_down) throw std::runtime_error("connect refused");
			auto out = services;
			out.generated_at = static_cast<double>(net.now);
			for (auto& each : out.services) each.checked_at = static_cast<double>(net.now);
			return out;
		};
		runtime->connect(deps);
	}
	void hub_answers(bool up) const {
		auto status = hub::validate_hub_status(sample_status("actio", shared::format_iso_ms(net.now)));
		board->record("actio", up ? hub::ReadOutcome{std::get<hub::HubStatus>(std::move(status)), {}} : hub::ReadOutcome{std::nullopt, "timeout"}, net.now);
	}
	[[nodiscard]] Json get(const http::RequestContext& who = InboundSites::admin()) const { return answer_of(http::handle_event_feed(deps.event_feed, InboundSites::request("GET", "/v1/event-feed"), who)).body; }
	//新しい順の "出どころ 種類"
	[[nodiscard]] std::string kinds() const {
		std::string out;
		const auto body = get();
		for (const auto& event : body.at("events")) out += (out.empty() ? "" : ", ") + event.at("origin").get<std::string>() + " " + event.at("kind").get<std::string>();
		return out;
	}
	[[nodiscard]] std::string state(const std::string& origin) const {
		const auto body = get();
		const auto& rows = body.at("sources");
		return std::ranges::find_if(rows, [&](const Json& row) { return row.at("origin") == origin; })->at("state");
	}
};

} // namespace

LAPILLI_TEST("既定で入る。0 で切り、DB が無ければ未設定は静かに切り、明示 1 は止める") {
	using Values = std::map<std::string, std::string, std::less<>>;
	const auto read = [](Values values, bool db = true) { return app::read_event_feed_options(config::MapEnv(std::move(values)), db); };
	//項目11: 未設定 + DB あり = 入る。未設定 + DB 無し = 静かに切る。明示 1 + DB 無し = 止める
	LAPILLI_CHECK_EQ(read({})->keep_days, 30);
	LAPILLI_CHECK(!read({}, false));
	LAPILLI_CHECK_THROWS(read({{"CONCORDIA_EVENT_FEED", "1"}}, false));
	LAPILLI_CHECK(!read({{"CONCORDIA_EVENT_FEED", "0"}}));
	LAPILLI_CHECK(!read({{"CONCORDIA_EVENT_FEED", "0"}, {"CONCORDIA_EVENT_FEED_RETENTION_DAYS", "5"}}));
	LAPILLI_CHECK_THROWS(read({{"CONCORDIA_EVENT_FEED", "yes"}}));
	LAPILLI_CHECK_EQ(read({{"CONCORDIA_EVENT_FEED", "1"}})->keep_days, 30);
	LAPILLI_CHECK_EQ(read({{"CONCORDIA_EVENT_FEED_RETENTION_DAYS", "7"}})->keep_days, 7);
	for (const char* bad : {"0", "3651", "x", "-1"}) LAPILLI_CHECK_THROWS(read({{"CONCORDIA_EVENT_FEED", "1"}, {"CONCORDIA_EVENT_FEED_RETENTION_DAYS", bad}}));
	app::EventFeedRuntimeDeps bare;
	bare.now_ms = [] { return kNoon; };
	LAPILLI_CHECK_THROWS(app::EventFeedRuntime(std::move(bare)));
}

LAPILLI_TEST("拠点が本物の口に送った走行が一覧に出て、失効した拠点の分は消える") {
	World world;
	const auto send = [&](const std::string& snapshot, std::int64_t revision, const std::vector<std::pair<std::string, std::string>>& runs) {
		Json rows = Json::array();
		for (const auto& [id, state] : runs) {
			rows.push_back({{"schemaVersion", 1}, {"eventId", snapshot + id}, {"source", "nexus"}, {"provider", "claude"}, {"environment", "pc"}, {"nativeSessionId", id}, {"observedAt", shared::format_iso_ms(world.net.now)}, {"revision", revision}, {"state", state}, {"lictor", "unknown"}, {"taskKeys", Json::array()}});
		}
		const Json body{{"schemaVersion", 1}, {"snapshot", {{"snapshotId", snapshot}, {"complete", true}, {"observedAt", shared::format_iso_ms(world.net.now)}}}, {"observations", rows}};
		const auto told = answer_of(http::handle_nexus(world.deps.nexus, world.net.signed_request("site-a", "POST", "/v1/nexus/observations", body.dump()), {}));
		LAPILLI_CHECK_EQ(told.status, 200);
	};
	send("s1", 1, {{"r1", "active"}});
	world.net.now += kMinute;
	send("s2", 2, {{"r1", "active"}, {"r2", "active"}});
	LAPILLI_CHECK_EQ(world.kinds(), "nexus session.started");
	LAPILLI_CHECK_EQ(world.get(InboundSites::user("user-a")).at("events").size(), 1u);
	LAPILLI_CHECK(world.get(InboundSites::user("user-b")).at("events").empty());
	world.deps.federation_sites.disconnect_site("site-a");
	LAPILLI_CHECK(world.kinds().empty());
}

LAPILLI_TEST("元の 1 つが読めなくても、ほかは進む。記録は 1 度だけで、直れば元に戻る") {
	World world;
	world.runtime->look_near();
	world.runtime->look_far();
	world.revisor_down = true;
	world.net.now += kMinute;
	world.services.services.at(0).state = service_status::Health::down;
	const auto lines = world.logs.size();
	world.runtime->look_far();
	world.runtime->look_far();
	LAPILLI_CHECK_EQ(world.logs.size(), lines + 1);
	LAPILLI_CHECK_EQ(world.kinds(), "excubitor service.stopped");
	LAPILLI_CHECK_EQ(world.state("revisor"), "unreadable");
	LAPILLI_CHECK_EQ(world.state("excubitor"), "on");
	LAPILLI_CHECK_EQ(world.state("hooks"), "off");
	world.revisor_down = false;
	world.runtime->look_far();
	LAPILLI_CHECK_EQ(world.state("revisor"), "on");
	//表の形が合わない元があっても、ほかのカードは出る
	auto db = world.net.files.open();
	db.exec("CREATE TABLE loop_steps (broken TEXT)");
	control_cards::ControlCardRepository cards(world.net.files.open());
	control_cards::CardSourceItem item;
	item.source_kind = "hub:actio";
	item.source_key = "1";
	item.summary = "題";
	item.raised_at = world.net.now;
	cards.open("c1", item, world.net.now);
	world.runtime->look_near();
	LAPILLI_CHECK_EQ(world.kinds(), "cards card.raised, excubitor service.stopped");
	LAPILLI_CHECK_EQ(world.state("loops"), "unreadable");
}

LAPILLI_TEST("Hub は 2 分届かない時だけ。Excubitor が見ているサービスは二重に出さず、Excubitor が黙れば Hub の分を出す") {
	World world;
	world.hub_answers(true);
	world.runtime->look_far();
	world.runtime->look_near();
	const auto wait = [&](bool up, std::int64_t ms) {
		world.net.now += ms;
		world.hub_answers(up);
		world.runtime->look_near();
	};
	wait(false, kMinute);	//1 回落ちただけ
	wait(true, kMinute);
	LAPILLI_CHECK(world.kinds().empty());
	world.services.services.at(0).state = service_status::Health::down;
	world.runtime->look_far();
	wait(false, kMinute);
	wait(false, 3 * kMinute);
	LAPILLI_CHECK_EQ(world.kinds(), "excubitor service.stopped");
	wait(true, kMinute);
	world.services.services.at(0).state = service_status::Health::up;
	world.runtime->look_far();
	LAPILLI_CHECK_EQ(world.kinds(), "excubitor service.recovered, excubitor service.stopped");
	world.excubitor_down = true;
	world.runtime->look_far();
	wait(false, kMinute);
	wait(false, 3 * kMinute);
	LAPILLI_CHECK_EQ(world.get().at("events").at(0).at("kind"), "service.unreachable");
	LAPILLI_CHECK_EQ(world.get().at("events").at(0).at("at"), world.net.now - 3 * kMinute);	//気付いた時刻ではなく、届かなくなった時刻
}

LAPILLI_TEST("糸を始めて止められる。PR の知らせは、次の回を待たずに読む") {
	World world;
	world.runtime->start();
	world.runtime->review_changed();
	world.runtime->stop();
	world.runtime->review_changed();	//止めた後に呼ばれても困らない
}
