// Domain: nexus-intake
// @spec 各自の Nexus の設定を Cc で認める (v1)
#include "nexus/settings_approval.hpp"

#include "nexus/intake.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <utility>

namespace concordia::nexus {

using lapilli::json::Json;

namespace {

constexpr const char* kCardClosed = "settings_resolved";
const char* state_of(const SiteSettings& site) { return site.declined ? "declined" : "waiting"; }

} // namespace

SettingsApproval::SettingsApproval(SettingsStore& store, SettingsApprovalDeps deps) : store_(store), deps_(std::move(deps)) {
	for (const auto& site_id : store_.drop_former_owners(deps_.owners)) {
		if (const auto site = store_.find(site_id)) sync_card(*site);
	}
}

Json SettingsApproval::receive(const std::string& site_id, const Grants& grants) {
	const std::lock_guard lock(mutex_);
	const auto site = store_.put(site_id, grants, deps_.now_ms());
	sync_card(site);
	const auto id = site.request_id();
	return Json{{"ok", true}, {"revision", site.revision}, {"approved", grants_json(site.approved)},
		{"request", id ? Json{{"requestId", *id}, {"state", state_of(site)}, {"since", shared::format_iso_ms(site.since)}} : Json(nullptr)}};
}

SettingsApproval::Outcome SettingsApproval::decide(const std::string& site_id, const std::string& request_id, Action action, const std::string& owner) {
	const std::lock_guard lock(mutex_);
	const auto now = deps_.now_ms();
	auto decided = action == Action::Approve ? store_.approve(site_id, request_id, owner, now) : store_.decline(site_id, request_id, now);
	if (decided.done) sync_card(*decided.site);
	return {decided.done, std::move(decided.site)};
}

std::optional<SiteSettings> SettingsApproval::revoke(const std::string& site_id) {
	const std::lock_guard lock(mutex_);
	auto site = store_.revoke(site_id, deps_.now_ms());
	if (site) sync_card(*site);
	return site;
}

void SettingsApproval::forget(const std::string& site_id) {
	const std::lock_guard lock(mutex_);
	store_.forget(site_id);
	if (const auto site = store_.find(site_id)) sync_card(*site);
}

bool SettingsApproval::loop_approved(const std::string& site_id) {
	const auto site = store_.find(site_id);
	return site && allows(site->approved, kLoopEnabled);
}

std::optional<std::string> SettingsApproval::owner_of(const std::string& site_id) const {
	const auto owner = deps_.owners.find(site_id);
	return owner == deps_.owners.end() ? std::nullopt : std::optional(owner->second);
}

std::string SettingsApproval::name_of(const std::string& site_id) const {
	for (const auto& site : deps_.sites ? deps_.sites() : std::vector<MachineSite>{}) {
		if (site.site_id == site_id && site.name) return *site.name;
	}
	return site_id;
}

//鍵は変更の名前なので、中身が変われば別のカードになり、前のカードは閉じる
void SettingsApproval::sync_card(const SiteSettings& site) {
	if (!deps_.cards) return;
	const auto kind = std::string(kSettingsCardPrefix) + site.site_id;
	std::vector<control_cards::CardSourceItem> items;
	if (const auto id = site.request_id(); id && !site.declined) {
		control_cards::CardSourceItem item;
		item.source_kind = kind;
		item.source_key = *id;
		item.card_kind = control_cards::CardKind::human_judgment;
		item.summary = shared::clip_text("Nexus「" + name_of(site.site_id) + "」の設定に、認めるまで効かない変更が " + std::to_string(site.waiting().size()) + " 件あります", control_cards::kSummaryMaxChars);
		item.human_action = "中身を見て、認めるか断るかを選ぶ";
		item.raised_at = site.since;
		item.owner_user_id = owner_for(deps_.owners, site.site_id);
		items.push_back(std::move(item));
	}
	control_cards::sync_source_cards(*deps_.cards, kind, items, deps_.new_id, deps_.now_ms(), kCardClosed);
}

Json SettingsApproval::view_json(const SiteSettings& site) const {
	const auto time = [](const std::optional<std::int64_t>& at) { return at ? Json(shared::format_iso_ms(*at)) : Json(nullptr); };
	const auto owner = owner_of(site.site_id);
	const auto waiting = site.waiting();
	Json request = nullptr;
	if (const auto id = site.request_id()) {
		request = Json{{"requestId", *id}, {"state", state_of(site)}, {"since", shared::format_iso_ms(site.since)}, {"added", describe(waiting)},
			{"removed", describe(replaced_models(site.approved, site.received))}};
	}
	return Json{{"siteId", site.site_id}, {"siteName", name_of(site.site_id)}, {"ownerUserId", owner ? Json(*owner) : Json(nullptr)}, {"revision", site.revision},
		{"approved", describe(site.approved)}, {"approvedAt", time(site.approved_at)}, {"receivedAt", time(site.received_at)}, {"request", std::move(request)}};
}

} // namespace concordia::nexus
