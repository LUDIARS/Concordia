// Domain: service-status
// TS 版 src/service-status/client.test.ts の parseMesh の場合を写したもの
#include "service_status/mesh.hpp"
#include "service_status/projection.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::service_status;
using lapilli::Json;

namespace {

Json mesh() {
	return Json::parse(R"({ "generated_at": 100, "stale_after_ms": 1000,
		"nodes": [{ "node": "HQ", "peer_id": null, "is_self": true, "status": "up", "stale": false, "scan_completed_at": 100 }],
		"coverage": [{ "code": "cc", "name": "Cc", "project_code": "Cc", "repository": "LUDIARS/Concordia",
			"nodes": [{ "node": "HQ", "covered": true, "health": "up", "checked_at": 100, "stale": false }] }] })");
}

std::string error_of(const Json& raw) {
	try {
		parse_mesh(raw);
	} catch (const MeshError& error) {
		return error.what();
	}
	return "<ok>";
}

} // namespace

LAPILLI_TEST("拠点名は本社の登録名を使い、観測はホスト名で結び、登録した拠点で絞る") {
	Json raw = mesh();
	raw["nodes"] = Json::parse(R"([{ "node": "remote-host", "peer_id": "remote-id", "is_self": false, "status": "up", "stale": false, "scan_completed_at": 100 }])");
	raw["registered_peers"] = Json::parse(R"([{ "id": "remote-id", "name": "Private Site", "enabled": true }])");
	raw["coverage"][0]["nodes"][0]["node"] = "remote-host";
	const auto snapshot = parse_mesh(raw);
	LAPILLI_CHECK_EQ(snapshot.sites[0].name, std::string("Private Site"));
	LAPILLI_CHECK_EQ(snapshot.services[0].site_id, std::string("peer:remote-id"));
	for (const auto& site : snapshot.sites) LAPILLI_CHECK(site.name.find("remote-host") == std::string::npos);
	const auto visibility = create_visibility_policy(VisibilityInput{{"Private Site"}, {}, {}, {}, {}});
	LAPILLI_CHECK_EQ(project_status(snapshot, std::nullopt, 100, visibility).running.size(), std::size_t{1});
	LAPILLI_CHECK(project_status(snapshot, StatusSelection{{"peer:remote-id"}, {status_service_key("peer:remote-id", "cc")}}, 100, visibility).sites.empty());
	LAPILLI_CHECK(status_candidates(snapshot, {"peer:remote-id"}, visibility).sites.empty());
	raw["registered_peers"][0]["name"] = "Renamed Site";
	const auto renamed = parse_mesh(raw);
	LAPILLI_CHECK_EQ(renamed.services[0].site_id, snapshot.services[0].site_id);
	LAPILLI_CHECK_EQ(renamed.sites[0].name, std::string("Renamed Site"));
}

LAPILLI_TEST("登録がない・無効・曖昧なら拒み、ホスト名で代用しない") {
	Json raw = mesh();
	raw["nodes"][0]["node"] = "remote-host";
	raw["nodes"][0]["is_self"] = false;
	raw["nodes"][0]["peer_id"] = "remote-id";
	LAPILLI_CHECK_EQ(error_of(raw), std::string("registered_site_unavailable"));
	Json peer = Json::parse(R"({ "id": "remote-id", "name": "Registered Site", "enabled": false })");
	raw["registered_peers"] = Json::array({peer});
	LAPILLI_CHECK_EQ(error_of(raw), std::string("registered_site_unavailable"));
	peer["enabled"] = true;
	raw["registered_peers"] = Json::array({peer, peer});
	LAPILLI_CHECK_EQ(error_of(raw), std::string("ambiguous_registered_site"));
}

LAPILLI_TEST("出すのは最小の項目だけ (余分な項目は落とす)") {
	Json raw = mesh();
	raw["secret"] = "not exposed";
	raw["links"] = Json::parse(R"([{ "url": "secret" }])");
	const auto snapshot = parse_mesh(raw);
	LAPILLI_CHECK_EQ(snapshot.generated_at, 100.0);
	LAPILLI_CHECK_EQ(snapshot.stale_after_ms, 1000.0);
	LAPILLI_CHECK(snapshot.sites == (std::vector<StatusSite>{{"self", "HQ", true, true, false}}));
	LAPILLI_CHECK(snapshot.services == (std::vector<StatusService>{
		{"self", "cc", "Cc", std::string("Cc"), std::string("LUDIARS/Concordia"), Health::up, 100.0}}));
}

LAPILLI_TEST("拠点が曖昧なら拒み、走査のない拠点を新しいとみなさない") {
	Json dup = mesh();
	dup["nodes"].push_back(dup["nodes"][0]);
	LAPILLI_CHECK_EQ(error_of(dup), std::string("ambiguous_site_identity"));
	Json no_scan = mesh();
	no_scan["nodes"][0]["scan_completed_at"] = nullptr;
	LAPILLI_CHECK(parse_mesh(no_scan).sites[0].stale);
	Json future = mesh();
	future["nodes"][0]["scan_completed_at"] = 101;
	LAPILLI_CHECK(parse_mesh(future).sites[0].stale);
	Json dup_service = mesh();
	dup_service["coverage"].push_back(dup_service["coverage"][0]);
	LAPILLI_CHECK_EQ(error_of(dup_service), std::string("ambiguous_service_identity"));
}

LAPILLI_TEST("型に合わない mesh は拒む (zod の検査と同じ範囲)") {
	Json no_generated = mesh();
	no_generated.erase("generated_at");
	LAPILLI_CHECK_EQ(error_of(no_generated), std::string("invalid_mesh"));
	Json bad_stale = mesh();
	bad_stale["stale_after_ms"] = 0;
	LAPILLI_CHECK_EQ(error_of(bad_stale), std::string("invalid_mesh"));
	Json bad_health = mesh();
	bad_health["coverage"][0]["nodes"][0]["health"] = "running";
	LAPILLI_CHECK_EQ(error_of(bad_health), std::string("invalid_mesh"));
	Json no_peer_key = mesh();
	no_peer_key["nodes"][0].erase("peer_id");
	LAPILLI_CHECK_EQ(error_of(no_peer_key), std::string("invalid_mesh"));
	Json no_repository = mesh();
	no_repository["coverage"][0].erase("repository");
	LAPILLI_CHECK_EQ(error_of(no_repository), std::string("<ok>"));
	Json blank_name = mesh();
	blank_name["nodes"][0]["is_self"] = false;
	blank_name["nodes"][0]["peer_id"] = "p";
	blank_name["registered_peers"] = Json::parse(R"([{ "id": "p", "name": "   ", "enabled": true }])");
	LAPILLI_CHECK_EQ(error_of(blank_name), std::string("invalid_mesh"));
}

LAPILLI_TEST("古い観測の stale は unknown にする") {
	Json raw = mesh();
	raw["coverage"][0]["nodes"][0]["stale"] = true;
	LAPILLI_CHECK(parse_mesh(raw).services[0].state == Health::unknown);
}
