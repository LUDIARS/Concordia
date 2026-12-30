// Domain: service-status
// TS 版 src/service-status/policy.test.ts の場合を写したもの
#include "service_status/projection.hpp"

#include <lapilli/test/check.hpp>
#include <algorithm>

using namespace concordia::service_status;

namespace {

constexpr double kNow = 1'000'000;

const VisibilityPolicy& visibility() {
	static const VisibilityPolicy policy = create_visibility_policy(VisibilityInput{
		{"restricted-site"}, {"rp"}, {"restricted-service", "restricted-project"}, {"ho"}, {"head-office-only"}});
	return policy;
}

StatusService service(std::string site, std::string code, std::string name, std::optional<std::string> project,
	std::optional<std::string> repository) {
	return StatusService{std::move(site), std::move(code), std::move(name), std::move(project), std::move(repository), Health::up, kNow};
}

StatusSnapshot snapshot() {
	StatusSnapshot s;
	s.generated_at = kNow;
	s.stale_after_ms = 60'000;
	s.sites = {
		{"self", "HQ", true, true, false},
		{"peer:glab", "GLAB", false, true, false},
		{"peer:restricted", "Restricted Site", false, true, false},
	};
	s.services = {
		service("self", "concordia", "Concordia", "Cc", "LUDIARS/Concordia"),
		service("self", "head-office-only", "Head office only", "Ho", "internal/head-office-only"),
		service("peer:glab", "glab", "GLAB", "glab", "LUDIARS/GLAB"),
		service("peer:glab", "head-office-only", "Head office only", "Ho", std::nullopt),
		service("peer:restricted", "secret-service", "Private service", std::nullopt, std::nullopt),
	};
	for (const char* code : {"rp", "restricted-service", "restricted-project"}) {
		s.services.push_back(service("peer:glab", code, code, std::string(code), std::nullopt));
	}
	return s;
}

StatusSelection select_all(const StatusSnapshot& s) {
	StatusSelection selection;
	for (const auto& site : s.sites) selection.sites.push_back(site.id);
	for (const auto& svc : s.services) selection.services.push_back(status_service_key(svc.site_id, svc.code));
	return selection;
}

std::vector<std::string> running_keys(const StatusProjection& p) {
	std::vector<std::string> out;
	for (const auto& svc : p.running) out.push_back(svc.site_id + "/" + svc.code);
	return out;
}

bool mentions(const StatusProjection& p, const std::string& text) {
	for (const auto& site : p.sites) if (site.name == text) return true;
	for (const auto& svc : p.services) if (svc.name == text) return true;
	return false;
}

} // namespace

LAPILLI_TEST("本社は新しい稼働中をすべて見る。子会社は設定で非公開を見られない") {
	const auto data = snapshot();
	LAPILLI_CHECK_EQ(project_status(data, std::nullopt, kNow, visibility()).running.size(), std::size_t{8});
	const auto result = project_status(data, select_all(data), kNow, visibility());
	LAPILLI_CHECK((running_keys(result) == std::vector<std::string>{"self/concordia", "peer:glab/glab", "peer:glab/head-office-only"}));
	LAPILLI_CHECK(!mentions(result, "Restricted Site"));
	LAPILLI_CHECK(!mentions(result, "Private service"));
	for (const auto& svc : project_status(data, std::nullopt, kNow, visibility()).services) {
		LAPILLI_CHECK(!svc.repository && !svc.project);
	}
}

LAPILLI_TEST("両方の絞り込みが要り、既定は空。非公開の候補は数える前に除く") {
	const auto data = snapshot();
	LAPILLI_CHECK(project_status(data, StatusSelection{}, kNow, visibility()).services.empty());
	LAPILLI_CHECK(project_status(data, StatusSelection{{"peer:glab"}, {status_service_key("self", "concordia")}}, kNow, visibility()).running.empty());
	const auto choices = status_candidates(data, {"self", "peer:restricted"}, visibility());
	LAPILLI_CHECK((choices.sites == std::vector<CandidateSite>{{"self", "HQ"}, {"peer:glab", "GLAB"}}));
	LAPILLI_CHECK_EQ(choices.services.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(choices.services[0].code, std::string("concordia"));
}

LAPILLI_TEST("同じ code でも拠点が違えば別の候補") {
	auto data = snapshot();
	auto copy = data.services[0];
	copy.site_id = "peer:glab";
	copy.name = "Concordia replica";
	data.services.push_back(copy);
	const auto choices = status_candidates(data, {"self", "peer:glab"}, visibility());
	std::vector<std::string> keys;
	for (const auto& c : choices.services) if (c.code == "concordia") keys.push_back(c.key);
	LAPILLI_CHECK((keys == std::vector<std::string>{status_service_key("self", "concordia"), status_service_key("peer:glab", "concordia")}));
}

LAPILLI_TEST("非公開の repository・名前は、公開に見える code より優先する") {
	for (const char* name : {"restricted-service", "restricted-project", "rp"}) {
		auto data = snapshot();
		auto svc = data.services[0];
		svc.project = "public";
		svc.code = "public";
		svc.name = "public";
		svc.repository = std::string("LUDIARS/") + name;
		data.services = {svc};
		const StatusSelection selection{{"self"}, {status_service_key("self", "public")}};
		LAPILLI_CHECK(project_status(data, selection, kNow, visibility()).services.empty());
		data.services[0].repository = std::string("synthetic\\") + name;
		LAPILLI_CHECK(project_status(data, selection, kNow, visibility()).services.empty());
	}
}

LAPILLI_TEST("古い観測・切れた拠点・古い表は稼働中とみなさない") {
	auto data = snapshot();
	data.sites[1].connected = false;
	data.services[0].checked_at = kNow - 60'001;
	const auto keys = running_keys(project_status(data, std::nullopt, kNow, visibility()));
	LAPILLI_CHECK(std::find(keys.begin(), keys.end(), "peer:glab/glab") == keys.end());
	LAPILLI_CHECK(std::find(keys.begin(), keys.end(), "self/concordia") == keys.end());
	LAPILLI_CHECK(project_status(data, std::nullopt, kNow + 60'001, visibility()).running.empty());
	data.services[0].checked_at = kNow + 1;
	const auto future = running_keys(project_status(data, std::nullopt, kNow, visibility()));
	LAPILLI_CHECK(std::find(future.begin(), future.end(), "self/concordia") == future.end());
}

LAPILLI_TEST("設定で外したサービスの停止を作り出さない") {
	LAPILLI_CHECK(status_changes(snapshot().services, {}).empty());
	LAPILLI_CHECK(status_changes(std::nullopt, snapshot().services).empty());
	auto next = snapshot().services;
	next[0].state = Health::down;
	const auto changes = status_changes(snapshot().services, next);
	LAPILLI_CHECK_EQ(changes.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(changes[0].code, std::string("concordia"));
	LAPILLI_CHECK(changes[0].before == Health::up && changes[0].after == Health::down);
}

LAPILLI_TEST("toLowerCase で ASCII になる文字も JS と同じく名前に数える") {
	LAPILLI_CHECK_EQ(visibility_token("R\xE2\x84\xAAP"), std::string("rkp"));
	LAPILLI_CHECK_EQ(visibility_token("\xC4\xB0" "D-9_x"), std::string("id9x"));
	LAPILLI_CHECK_EQ(visibility_token("Ünïcode"), std::string("ncode"));
}

LAPILLI_TEST("本番の除外ダイジェストは TS 版と同じ値を持つ") {
	const auto& policy = default_visibility_policy();
	LAPILLI_CHECK_EQ(policy.restricted_sites.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(policy.restricted_services.size(), std::size_t{5});
	LAPILLI_CHECK_EQ(policy.restricted_service_prefixes.size(), std::size_t{4});
	LAPILLI_CHECK_EQ(policy.head_office_only_services.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(policy.head_office_only_service_prefixes.size(), std::size_t{1});
}
