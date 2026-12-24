// Domain: gen5-flow
// Gen5 の状態の use case と GET /v1/gen5/projects/:code/status (TS 版 project-status.test.ts と契約 C1)
#include "gen5/status_json.hpp"
#include "gen5/status_service.hpp"
#include "http/routes.hpp"

#include <lapilli/test/check.hpp>

#include <atomic>
#include <mutex>
#include <stdexcept>

using namespace concordia;
using namespace concordia::gen5;
using lapilli::Json;

namespace {

constexpr std::int64_t kNow = 1'000'000'000;

struct FakeProjects : ProjectRegistry {
	std::vector<ProjectCodeCandidate> rows{{"ICE", "ICE"}};
	std::vector<ProjectCodeCandidate> list() const override { return rows; }
};

struct FakeSignals : SignalSource {
	bool fail = false;
	mutable std::string seen_code;
	mutable std::vector<ProjectCodeCandidate> seen_registered;
	std::vector<Signal> signals(const std::string& code, const std::vector<ProjectCodeCandidate>& registered) const override {
		seen_code = code;
		seen_registered = registered;
		if (fail) throw std::runtime_error("SQLITE_BUSY secret-ish detail");
		return {Signal{6, "ig", "playtest-review", "s", kNow - 60'000, kNow - 60'000}};
	}
};

struct FakeServices : ServiceSource {
	bool fail = false;
	std::vector<ExcubitorService> services() const override {
		if (fail) throw std::runtime_error("connect ECONNREFUSED");
		return {{"ingenium", "Ingenium", "running"}};
	}
};

struct FakeActio : ActioTaskSource {
	std::optional<SourceFailure> failure;
	mutable std::string seen_code;
	mutable std::string seen_name;
	ActioTasks open_tasks(const std::string& code, const std::string& name) const override {
		seen_code = code;
		seen_name = name;
		if (failure) throw *failure;
		return {{{"t1", "T", "open", std::string("ai"), std::nullopt, std::nullopt}}, false};
	}
};

struct World {
	FakeProjects projects;
	FakeSignals signals;
	FakeServices services;
	FakeActio actio;
	std::mutex warn_mutex;
	std::vector<std::pair<std::string, std::string>> warned;

	StatusService service() {
		StatusDeps deps;
		deps.projects = &projects;
		deps.signals = &signals;
		deps.services = &services;
		deps.actio = &actio;
		deps.now = [] { return kNow; };
		deps.warn = [this](const char* source, SourceErrorCode code) {
			std::lock_guard lock(warn_mutex);
			warned.emplace_back(source, source_error_code_name(code));
		};
		return StatusService(std::move(deps));
	}
};

lapilli::http::ServerRequest get(std::string path) {
	lapilli::http::ServerRequest r;
	r.method = "GET";
	r.path = path;
	r.target = std::move(path);
	return r;
}

} // namespace

LAPILLI_TEST("3 つの源を合わせて返す") {
	World w;
	const auto status = w.service().project_status("ICE");
	LAPILLI_CHECK(status.has_value());
	LAPILLI_CHECK_EQ(status->project_code, std::string("ICE"));
	LAPILLI_CHECK_EQ(status->generated_at, kNow);
	LAPILLI_CHECK_EQ(*status->current_step, 1);
	LAPILLI_CHECK(!status->signals_error && !status->services_error && !status->actio_error);
	LAPILLI_CHECK_EQ(status->steps.size(), std::size_t(8));
	LAPILLI_CHECK(status->steps[0].state == StepState::Active);
	LAPILLI_CHECK_EQ(*status->steps[0].last_event->seq, std::int64_t(6));
	LAPILLI_CHECK(status->service_items[0].state == ServiceState::Running);
	LAPILLI_CHECK_EQ(status->actio.tasks.size(), std::size_t(1));
	LAPILLI_CHECK(!status->cycle);
}

LAPILLI_TEST("大小違いのコードは登録コードに寄せ、決まらなければ無し。源には登録コードと名前を渡す") {
	World w;
	LAPILLI_CHECK_EQ(w.service().project_status("ice")->project_code, std::string("ICE"));
	LAPILLI_CHECK(!w.service().project_status("nope"));
	w.projects.rows = {{"Ai", "Amicii"}};
	w.service().project_status("Ai");
	LAPILLI_CHECK_EQ(w.actio.seen_code, std::string("Ai"));
	LAPILLI_CHECK_EQ(w.actio.seen_name, std::string("Amicii"));
	LAPILLI_CHECK_EQ(w.signals.seen_code, std::string("Ai"));
	LAPILLI_CHECK_EQ(w.signals.seen_registered.size(), std::size_t(1));
	LAPILLI_CHECK_EQ(w.signals.seen_registered[0].project, std::string("Amicii"));
}

LAPILLI_TEST("1 つの源の失敗は他を止めず、その源の error に理由を入れる (空の成功にしない)") {
	World w;
	w.signals.fail = true;
	w.services.fail = true;
	const auto status = w.service().project_status("ICE");
	LAPILLI_CHECK(!status->current_step);
	for (const auto& step : status->steps) LAPILLI_CHECK(step.state == StepState::Unknown);
	LAPILLI_CHECK(status->signals_error->code == SourceErrorCode::SignalsUnavailable);
	LAPILLI_CHECK(status->signals_error->message.find("SQLITE_BUSY") == std::string::npos);
	LAPILLI_CHECK(status->service_items.empty());
	LAPILLI_CHECK(status->services_error->code == SourceErrorCode::ExcubitorUnavailable);
	LAPILLI_CHECK(!status->actio_error);
	LAPILLI_CHECK_EQ(status->actio.tasks.size(), std::size_t(1));
	LAPILLI_CHECK_EQ(w.warned.size(), std::size_t(2));
	bool signals_warned = false, services_warned = false;
	for (const auto& [source, code] : w.warned) {
		if (source == "signals" && code == "signals_unavailable") signals_warned = true;
		if (source == "services" && code == "excubitor_unavailable") services_warned = true;
	}
	LAPILLI_CHECK(signals_warned && services_warned);
}

LAPILLI_TEST("SourceFailure の理由はそのまま返し、それ以外は既定の code と固定文") {
	World w;
	w.actio.failure = SourceFailure(SourceErrorCode::ActioBindingMissing, "紐付けなし");
	const auto status = w.service().project_status("ICE");
	LAPILLI_CHECK(status->actio.tasks.empty());
	LAPILLI_CHECK(!status->actio.truncated);
	LAPILLI_CHECK(status->actio_error->code == SourceErrorCode::ActioBindingMissing);
	LAPILLI_CHECK_EQ(status->actio_error->message, std::string("紐付けなし"));
	LAPILLI_CHECK(!status->signals_error);
	const auto other = to_source_error(std::make_exception_ptr(std::runtime_error("token=abc")), SourceErrorCode::ActioUnavailable);
	LAPILLI_CHECK(other.code == SourceErrorCode::ActioUnavailable);
	LAPILLI_CHECK_EQ(other.message, std::string("Actio からタスクを読めませんでした"));
}

LAPILLI_TEST("JSON は TS 版と同じ名前と順") {
	World w;
	w.signals.fail = true;
	const Json j = project_status_json(*w.service().project_status("ICE"));
	std::vector<std::string> keys;
	for (const auto& item : j.items()) keys.push_back(item.key());
	LAPILLI_CHECK(keys == (std::vector<std::string>{"project_code", "generated_at", "current_step", "cycle", "signals_error", "steps", "services", "actio"}));
	LAPILLI_CHECK(j["current_step"].is_null());
	LAPILLI_CHECK_EQ(j["signals_error"]["code"].get<std::string>(), std::string("signals_unavailable"));
	LAPILLI_CHECK_EQ(j["steps"][0]["state"].get<std::string>(), std::string("unknown"));
	LAPILLI_CHECK(j["steps"][0]["last_event"].is_null());
	LAPILLI_CHECK_EQ(j["steps"][6]["owner"].get<std::string>(), std::string("Cc セッション → Anatomia・Augur → Revisor"));
	LAPILLI_CHECK_EQ(j["services"]["items"][0]["gen5_steps"].dump(), std::string("[1,2,8]"));
	LAPILLI_CHECK(j["services"]["error"].is_null());
	LAPILLI_CHECK_EQ(j["actio"]["tasks"][0]["executor_type"].get<std::string>(), std::string("ai"));
	LAPILLI_CHECK(j["actio"]["tasks"][0]["sprint_id"].is_null());
	LAPILLI_CHECK_EQ(j["actio"]["truncated"].get<bool>(), false);
}

LAPILLI_TEST("GET /v1/gen5/projects/:code/status: 200・404・405・503 と no-store") {
	World w;
	const StatusService service = w.service();
	http::RouteDeps deps;
	deps.mode = config::ModeDecision{config::Mode::solo, std::string("owner")};
	deps.clock = [] { return kNow; };
	deps.gen5 = &service;
	const http::Routes routes(deps);

	const auto ok = routes.handle(get("/v1/gen5/projects/ice/status"));
	LAPILLI_CHECK_EQ(ok.status, 200);
	LAPILLI_CHECK_EQ(*lapilli::http::header_value(ok.headers, "cache-control"), std::string("no-store"));
	LAPILLI_CHECK_EQ(lapilli::json::parse(ok.body)["project_code"].get<std::string>(), std::string("ICE"));

	const auto missing = routes.handle(get("/v1/gen5/projects/nope/status"));
	LAPILLI_CHECK_EQ(missing.status, 404);
	LAPILLI_CHECK_EQ(lapilli::json::parse(missing.body)["error"].get<std::string>(), std::string("project_not_registered"));
	LAPILLI_CHECK_EQ(*lapilli::http::header_value(missing.headers, "cache-control"), std::string("no-store"));

	//percent を戻してから照合する
	LAPILLI_CHECK_EQ(routes.handle(get("/v1/gen5/projects/%49CE/status")).status, 200);
	LAPILLI_CHECK_EQ(routes.handle(get("/v1/gen5/projects/a/b/status")).status, 404);
	LAPILLI_CHECK_EQ(routes.handle(get("/v1/gen5/projects//status")).status, 404);

	auto post = get("/v1/gen5/projects/ICE/status");
	post.method = "POST";
	LAPILLI_CHECK_EQ(routes.handle(post).status, 405);

	http::RouteDeps without = deps;
	without.gen5 = nullptr;
	const auto unavailable = http::Routes(without).handle(get("/v1/gen5/projects/ICE/status"));
	LAPILLI_CHECK_EQ(unavailable.status, 503);
}
