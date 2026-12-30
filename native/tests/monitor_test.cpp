// Domain: nexus-intake
// 監視の画面とセッションの一覧を Nexus の観測から作る口 (計画の決定 57)。期待値は native/parity/fixtures/monitor.json
#include "http/monitor_routes.hpp"
#include "nexus/session_view.hpp"
#include "settings_support.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <stdexcept>

using namespace concordia;
using lapilli::http::ServerRequest;
using lapilli::json::Json;
using test::load_fixture;
using test::same;

namespace {

void apply(nexus::ObservationStore& store, const std::string& site, const Json& observation, std::int64_t received_ms) {
	const Json body = Json{{"schemaVersion", 1}, {"snapshot", Json{{"snapshotId", "s-1"}, {"complete", false}, {"observedAt", observation.at("observedAt")}}},
		{"observations", Json::array({observation})}};
	const auto parsed = nexus::parse_observation_report(lapilli::json::stringify(body));
	if (!parsed.value) throw std::runtime_error(parsed.error);
	store.apply(site, *parsed.value, received_ms);
}

struct Fixture {
	Json data = load_fixture("monitor.json");
	nexus::ObservationStore store;
	http::MonitorRouteDeps deps;
	Fixture() {
		for (const auto& o : data.at("observations")) {
			apply(store, o.at("site").get<std::string>(), o.at("observation"), *shared::parse_iso_ms(o.at("received").get<std::string>()));
		}
		deps.observations = &store;
		deps.accepts_observations = true;
		deps.owners = {{"site-a", "user-a"}};
		deps.now_ms = [now = data.at("now").get<std::int64_t>()] { return now; };
		deps.workspace_roots = [roots = data.at("workspace_roots").get<std::vector<std::string>>()] { return roots; };
	}
};

ServerRequest request(const std::string& target, std::string method = "GET") {
	ServerRequest r;
	r.method = std::move(method);
	r.target = target;
	const auto mark = target.find('?');
	r.path = target.substr(0, mark);
	if (mark != std::string::npos) r.query = target.substr(mark + 1);
	return r;
}

http::RequestContext viewer(std::optional<std::string> user, bool admin) {
	http::RequestContext c;
	c.viewer.user_id = std::move(user);
	c.viewer.is_admin = admin;
	return c;
}

Json body_of(const lapilli::http::ServerResponse& response) { return lapilli::json::parse(response.body); }

std::vector<std::string> ids(const Json& rows, const char* key = "id") {
	std::vector<std::string> out;
	for (const auto& row : rows) out.push_back(row.at(key).get<std::string>());
	return out;
}

} // namespace

LAPILLI_TEST("監視の口: 行の形・プロジェクトの数・衝突・負荷の口が TS 版と同じ") {
	Fixture f;
	for (const auto& expected : f.data.at("monitor")) {
		const auto target = expected.at("target").get<std::string>();
		const auto got = http::handle_monitor(f.deps, request("/v1/monitor" + (target == "/" ? std::string() : target)), viewer(std::nullopt, true));
		LAPILLI_CHECK(got.has_value());
		LAPILLI_CHECK_EQ(got->status, expected.at("status").get<int>());
		auto body = body_of(*got);
		if (target.find("repo=Lapilli&branch=") != std::string::npos) {
			//C++ 版だけの違い: 観測は枝を持たないので、枝で絞らずに、同じプロジェクトの走行を返す (TS 版は空)
			LAPILLI_CHECK_EQ(ids(body.at("conflicts")).size(), std::size_t{1});
			body["conflicts"] = Json::array();
		}
		LAPILLI_CHECK(same(body, expected.at("body"), target));
	}
}

LAPILLI_TEST("管制のセッションの一覧: 進捗ボードの行 + プランと進捗が TS 版と同じ形、拠点の口が無ければ 409") {
	Fixture f;
	const auto got = http::handle_monitor(f.deps, request("/v1/control/sessions"), viewer(std::nullopt, true));
	LAPILLI_CHECK_EQ(got->status, 200);
	LAPILLI_CHECK(same(body_of(*got), f.data.at("control").at("on").at("body"), "control"));
	LAPILLI_CHECK_EQ(std::string(lapilli::http::header_value(got->headers, "cache-control").value_or("")), std::string("no-store"));
	f.deps.accepts_observations = false;
	const auto off = http::handle_monitor(f.deps, request("/v1/control/sessions"), viewer(std::nullopt, true));
	LAPILLI_CHECK_EQ(off->status, 409);
	LAPILLI_CHECK(same(body_of(*off), f.data.at("control").at("off").at("body"), "control off"));
}

LAPILLI_TEST("見せる範囲: 持ち主は自分の拠点だけ、他の人には空。衝突の数にも他人の走行を混ぜない") {
	Fixture f;
	const auto mine = body_of(*http::handle_monitor(f.deps, request("/v1/monitor"), viewer(std::string("user-a"), false)));
	LAPILLI_CHECK(ids(mine.at("active")) == (std::vector<std::string>{"run-1", "run-2", "run-3", "run-4", "run-5"}));
	LAPILLI_CHECK(ids(mine.at("lost")) == (std::vector<std::string>{"run-6"}));
	const auto other = body_of(*http::handle_monitor(f.deps, request("/v1/monitor"), viewer(std::string("user-b"), false)));
	for (const char* key : {"active", "lost", "recent_ended", "repos"}) LAPILLI_CHECK(other.at(key).empty());
	const auto sessions = body_of(*http::handle_monitor(f.deps, request("/v1/control/sessions"), viewer(std::string("user-b"), false)));
	LAPILLI_CHECK(sessions.at("items").empty());
	const auto nobody = body_of(*http::handle_monitor(f.deps, request("/v1/monitor/conflicts?repo=Lapilli"), viewer(std::nullopt, false)));
	LAPILLI_CHECK(nobody.at("conflicts").empty() && nobody.at("branches").empty());
}

LAPILLI_TEST("衝突: checkout の道や owner/repo で尋ねても、観測のプロジェクトの鍵と照らす") {
	Fixture f;
	for (const char* repo : {"E:%5CDocument%5CArs%5CLapilli", "/home/x/lapilli/", "LUDIARS/Lapilli"}) {
		const auto got = body_of(*http::handle_monitor(f.deps, request(std::string("/v1/monitor/conflicts?repo=") + repo), viewer(std::nullopt, true)));
		LAPILLI_CHECK(ids(got.at("conflicts")) == (std::vector<std::string>{"run-3"}));
		//枝で尋ねても、観測に枝が無いので、重なりうる走行として出す
		const auto by_branch = body_of(*http::handle_monitor(f.deps, request(std::string("/v1/monitor/conflicts?branch=main&repo=") + repo), viewer(std::nullopt, true)));
		LAPILLI_CHECK(ids(by_branch.at("conflicts")) == (std::vector<std::string>{"run-3"}));
		LAPILLI_CHECK(by_branch.at("conflicts").at(0).at("branch").is_null());
	}
}

LAPILLI_TEST("口の範囲: 読むだけ。知らない道は 404、前が同じだけの道は取らない") {
	Fixture f;
	const auto admin = viewer(std::nullopt, true);
	LAPILLI_CHECK_EQ(http::handle_monitor(f.deps, request("/v1/monitor", "POST"), admin)->status, 405);
	LAPILLI_CHECK_EQ(http::handle_monitor(f.deps, request("/v1/monitor/other"), admin)->status, 404);
	LAPILLI_CHECK_EQ(http::handle_monitor(f.deps, request("/v1/monitor/metrics/session/"), admin)->status, 404);
	LAPILLI_CHECK(!http::handle_monitor(f.deps, request("/v1/monitors"), admin).has_value());
	LAPILLI_CHECK(!http::handle_monitor(f.deps, request("/v1/control/cards"), admin).has_value());
	f.deps.observations = nullptr;
	LAPILLI_CHECK_EQ(http::handle_monitor(f.deps, request("/v1/monitor"), admin)->status, 503);
}
