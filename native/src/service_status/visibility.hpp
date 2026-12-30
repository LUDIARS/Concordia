// Domain: service-status
// 公開してよい拠点・サービスの判定 (TS 版 visibility.ts)。守る名前は一方向のダイジェストでだけ持つ。
#pragma once
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::service_status {

struct VisibilityPolicy {
	std::set<std::string> restricted_sites;
	std::set<std::string> restricted_services;
	std::set<std::string> restricted_service_prefixes;
	std::set<std::string> head_office_only_services;
	std::set<std::string> head_office_only_service_prefixes;
};

struct VisibilityInput {
	std::vector<std::string> restricted_sites;
	std::vector<std::string> restricted_services;
	std::vector<std::string> restricted_service_prefixes;
	std::vector<std::string> head_office_only_services;
	std::vector<std::string> head_office_only_service_prefixes;
};

//テスト・設定用: 名前からダイジェストの方針を作る
VisibilityPolicy create_visibility_policy(const VisibilityInput& input);

//本番の除外 (ダイジェストだけ。TS 版と同じ値)
const VisibilityPolicy& default_visibility_policy();

//value.toLowerCase().replace(/[^a-z0-9]/g, "")
std::string visibility_token(std::string_view value);

bool public_site(std::string_view site_name, const VisibilityPolicy& policy);

struct ServiceIdentity {
	std::string_view code;
	std::string_view name;
	const std::string* project = nullptr;
	const std::string* repository = nullptr;
};

bool public_service(const ServiceIdentity& service, std::string_view site_name, bool site_self, const VisibilityPolicy& policy);

} // namespace concordia::service_status
