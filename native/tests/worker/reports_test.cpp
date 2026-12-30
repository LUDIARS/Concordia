// Domain: execution-worker
// 子が送る状態: Nexus の申告の期限、変わった分だけを送ること、管制が受けられない間と落ちた後の取り直し。写しは本物、管制への道は偽物。
#include "state_mirror_support.hpp"
#include "worker/reports.hpp"

#include <atomic>
#include <chrono>
#include <thread>

using namespace concordia;
using namespace concordia::worker;
using lapilli::Json;

namespace {

const std::string kName = "concordia_worker_office";

//封筒を本物の写しへ渡す道
struct MirrorControl final : Control {
	test::MirrorWorld& world;
	std::mutex mutex;
	bool away = false;
	bool lose = false;	//受けた後の答えを落とす
	std::vector<Json> envelopes;
	explicit MirrorControl(test::MirrorWorld& mirror) : world(mirror) {}
	ControlAnswer launcher(session_runs::LauncherCall, const std::string&, const std::string&, const std::string&) override { return {500, "{}"}; }
	ControlAnswer attempt(session_runs::AttemptCall, const std::string&, const std::string&) override { return {500, "{}"}; }
	ControlAnswer recover(const std::string&) override { return {500, "{}"}; }
	ControlAnswer put(chain::RelayCall call, const std::string& body) override {
		const std::lock_guard lock(mutex);
		LAPILLI_CHECK(call == chain::RelayCall::State);
		if (away) return {503, R"({"error":"control_unreachable"})"};
		envelopes.push_back(Json::parse(body));
		const auto answer = world.mirror->receive({kName, kName, 1}, body);
		if (std::exchange(lose, false)) return {504, R"({"error":"control_no_answer"})"};
		return {200, answer.dump()};
	}
	[[nodiscard]] bool connected() const override { return true; }
	[[nodiscard]] std::string route() const override { return "wss"; }
	std::size_t sent() {
		const std::lock_guard lock(mutex);
		return envelopes.size();
	}
};

struct World {
	test::MirrorWorld mirror;
	MirrorControl control{mirror};
	std::unique_ptr<Store> store = Store::open(":memory:", [this] { return mirror.now; });
	Capabilities capabilities{[this] { return mirror.now; }};
	SelfState self{parts()};
	int epochs = 0;
	std::unique_ptr<state_mirror::ListReporter> reporter;

	World() { start(); }
	SelfState::Parts parts() {
		return {.control = &control, .store = store.get(), .capabilities = &capabilities, .worker = kName, .version = "v1", .settings_hash = std::string(64, 'a'), .now_ms = [this] { return mirror.now; }};
	}
	void start() {
		reporter = std::make_unique<state_mirror::ListReporter>(state_mirror::Reporter{kName, kName, 1}, state_mirror::kWorkerSource,
			state_mirror::ListReporter::Ports{.items = [this] { return self.items(); }, .control = state_port(control), .now_ms = [this] { return mirror.now; }, .new_epoch = [this] { return "epoch-" + std::to_string(++epochs); }});
	}
	state_mirror::ReportStep step(std::int64_t later = 5'000) {
		mirror.now += later;
		return reporter->step();
	}
	Json model(const char* name, bool available = true) const {
		return Json{{"provider", "claude"}, {"model", name}, {"version", "2026-12"}, {"operations", Json::array({"run"})}, {"efforts", Json::array({"high"})}, {"available", available},
			{"reason", available ? Json(nullptr) : Json("not_signed_in")}};
	}
	Json declaration(Json models, std::int64_t for_ms = 600'000) const {
		return Json{{"schemaVersion", 1}, {"observedAt", shared::format_iso_ms(mirror.now)}, {"expiresAt", shared::format_iso_ms(mirror.now + for_ms)}, {"settingsVersion", "s1"}, {"capabilities", std::move(models)}};
	}
	//対象 → 本文
	std::map<std::string, Json> shown() {
		std::map<std::string, Json> out;
		const auto stream = mirror.stream();
		for (const auto& item : stream.at("items")) out[item.at("subject").get<std::string>()] = item.at("body");
		return out;
	}
};
using enum state_mirror::ReportStep;

} // namespace

LAPILLI_TEST("自分の様子と、Nexus が申告した能力が管制の写しに出て、期限が切れると消える") {
	World world;
	LAPILLI_CHECK(world.step() == Sent);
	LAPILLI_CHECK_EQ(world.shown().size(), std::size_t{1});
	LAPILLI_CHECK(world.shown().at("worker/" + kName).at("capabilitiesUntil").is_null());
	LAPILLI_CHECK_EQ(world.capabilities.declare(world.declaration(Json::array({world.model("m1"), world.model("m2", false)})).dump()), std::string());
	LAPILLI_CHECK(world.step() == Sent);
	const auto shown = world.shown();
	LAPILLI_CHECK_EQ(shown.size(), std::size_t{3});
	int available = 0;
	for (const auto& [subject, body] : shown) {
		if (!subject.starts_with("capability/")) continue;
		available += body.at("available").get<bool>() ? 1 : 0;
		LAPILLI_CHECK_EQ(body.at("settingsVersion").get<std::string>(), std::string("s1"));
	}
	LAPILLI_CHECK_EQ(available, 1);
	//変わらない間は送らず、30 秒ごとに確かめたとだけ送る
	const auto before = world.control.sent();
	LAPILLI_CHECK(world.step() == Quiet);
	LAPILLI_CHECK(world.step(30'000) == Sent);
	LAPILLI_CHECK_EQ(world.control.envelopes.back().at("kind").get<std::string>(), std::string("confirmed"));
	LAPILLI_CHECK_EQ(world.control.sent(), before + 1);
	LAPILLI_CHECK(world.step(600'000) == Sent);
	LAPILLI_CHECK_EQ(world.shown().size(), std::size_t{1});
	LAPILLI_CHECK(world.shown().at("worker/" + kName).at("capabilitiesUntil").is_null());
}

LAPILLI_TEST("申告は全部を入れ替え、形の違う物・長すぎる期限・残量や鍵の欄は断って、前の物を残す") {
	World world;
	LAPILLI_CHECK_EQ(world.capabilities.declare(world.declaration(Json::array({world.model("m1")})).dump()), std::string());
	auto with = [&](const char* key, Json value) {
		auto one = world.model("m2");
		one[key] = std::move(value);
		return world.declaration(Json::array({std::move(one)}));
	};
	for (const auto& bad : {with("remaining", 5), with("plan", "max"), with("apiKey", "x"), with("model", ""), with("available", "yes"), world.declaration(Json::array(), 2 * 60 * 60 * 1000), world.declaration(Json::array(), 0),
			 world.declaration(Json::array({world.model("m2"), world.model("m2")})), Json::object()}) {
		LAPILLI_CHECK(!world.capabilities.declare(bad.dump()).empty());
	}
	LAPILLI_CHECK_EQ(world.capabilities.items().size(), std::size_t{1});
	const auto first = world.capabilities.items().at(0).at("subject");
	//前の申告より古い時刻は、時計が戻った物として断る
	auto older = world.declaration(Json::array());
	older["observedAt"] = shared::format_iso_ms(world.mirror.now - 1000);
	LAPILLI_CHECK_EQ(world.capabilities.declare(older.dump()), std::string("body.observedAt: is before the last declaration"));
	LAPILLI_CHECK_EQ(world.capabilities.items().size(), std::size_t{1});
	world.mirror.now += 1000;
	LAPILLI_CHECK_EQ(world.capabilities.declare(world.declaration(Json::array({world.model("m1")})).dump()), std::string());
	LAPILLI_CHECK_EQ(world.capabilities.items().at(0).at("subject"), first);	//同じ組は、同じ番号
	LAPILLI_CHECK_EQ(world.capabilities.declare(world.declaration(Json::array()).dump()), std::string());
	LAPILLI_CHECK(world.capabilities.items().empty());
}

LAPILLI_TEST("管制に渡せない間は同じ封筒を持ち、答えが失われても二重に数えず、どちらが落ちても追いつく") {
	World world;
	world.control.away = true;
	LAPILLI_CHECK(world.step() == ControlAway);
	LAPILLI_CHECK_EQ(world.reporter->reason(), std::string("control_unreachable"));
	LAPILLI_CHECK(world.step() == ControlAway);
	world.control.away = false;
	world.control.lose = true;
	LAPILLI_CHECK(world.step() == ControlAway);
	LAPILLI_CHECK(world.step() == Sent);
	LAPILLI_CHECK_EQ(world.control.envelopes.at(0), world.control.envelopes.at(1));	//同じ番号、同じ中身
	LAPILLI_CHECK_EQ(world.shown().size(), std::size_t{1});
	//子だけが上がり直す: 新しい epoch で全部
	world.start();
	LAPILLI_CHECK(world.step() == Sent);
	LAPILLI_CHECK_EQ(world.control.envelopes.back().at("epoch").get<std::string>(), std::string("epoch-2"));
	//管制の写しが無くなる: 続きは受けられず、次に全部を送る
	test::MirrorWorld fresh;
	world.mirror.files = std::move(fresh.files);
	world.mirror.restart();
	LAPILLI_CHECK_EQ(world.capabilities.declare(world.declaration(Json::array({world.model("m1")})).dump()), std::string());
	LAPILLI_CHECK(world.step() == Resync);
	LAPILLI_CHECK(world.step() == Sent);
	LAPILLI_CHECK_EQ(world.shown().size(), std::size_t{2});
}

LAPILLI_TEST("糸は設定した間隔で送り続け、止めるとすぐ終わる") {
	World world;
	std::vector<std::string> logs;
	const auto started = std::chrono::steady_clock::now();
	{
		Reports reports({.self = world.parts(), .revisor = [](std::uint16_t, const Json&) -> std::expected<Json, std::string> { return std::unexpected("revisor is not reachable"); },
			.log = [&](const std::string& line) {
				const std::lock_guard lock(world.control.mutex);
				logs.push_back(line);
			}});
		const auto done = [&] {
			const std::lock_guard lock(world.control.mutex);
			return !world.control.envelopes.empty() && !logs.empty();
		};
		while (!done() && std::chrono::steady_clock::now() - started < std::chrono::seconds(20)) std::this_thread::sleep_for(std::chrono::milliseconds(5));
		LAPILLI_CHECK(done());
	}
	LAPILLI_CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(4));
	LAPILLI_CHECK_EQ(logs.at(0), std::string("state report (revisor): revisor is not reachable"));
}
