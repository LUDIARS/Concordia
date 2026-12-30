// Domain: worker-gate
// @implements SPEC-CC-WORKER-GATE-ASSIGNMENTS
#include "worker_gate/assignments.hpp"

#include "chain/run_relay_contract.hpp"
#include "federation/protocol.hpp"
#include "shared/iso_time.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace concordia::worker_gate {

using lapilli::Json;

namespace {

constexpr std::size_t kMaxWorkers = 50;
constexpr std::size_t kMaxSites = 50;

std::set<std::string> read_sites(const Json& row) {
	std::set<std::string> out;
	for (const auto& site : lapilli::json::parse(row.at("sites").get<std::string>())) out.insert(site.get<std::string>());
	return out;
}

} // namespace

Assignments::Assignments(lapilli::sqlite::Database db, Options options)
	: store_((org::ensure_table(db, "worker_site_assignments", "CREATE TABLE worker_site_assignments (worker TEXT PRIMARY KEY, sites TEXT NOT NULL, assigned_at INTEGER NOT NULL, assigned_by TEXT NOT NULL)"), std::move(db)),
		  {"assigned_at"}),
	  options_(std::move(options)) {
	reload();
}

void Assignments::reload() {
	const auto rows = store_.read([](org::Tx& tx) { return tx.query("SELECT * FROM worker_site_assignments"); });
	std::map<std::string, std::set<std::string>, std::less<>> next;
	for (const auto& row : rows) next.emplace(row.at("worker").get<std::string>(), read_sites(row));
	const std::lock_guard lock(mutex_);
	sites_ = std::move(next);
}

Assignments::Assign Assignments::assign(const std::string& worker, const std::set<std::string>& sites, const std::string& by) {
	if (!chain::is_worker_name(worker)) return Assign::InvalidName;
	if (options_.taken_names.contains(worker)) return Assign::NameTaken;
	if (sites.empty() || sites.size() > kMaxSites || !std::ranges::all_of(sites, [this](const std::string& site) { return federation::is_site_id(site) && options_.site_exists(site); })) return Assign::InvalidSites;
	if (std::ranges::any_of(sites, [this](const std::string& site) { return options_.taken_sites.contains(site); })) return Assign::SiteTaken;
	const auto result = store_.write([&](org::Tx& tx) {
		const auto others = tx.query("SELECT * FROM worker_site_assignments WHERE worker<>?", {worker});
		for (const auto& row : others) {
			//1 つの拠点を 2 つのワーカーに任せない
			for (const auto& site : read_sites(row)) {
				if (sites.contains(site)) return Assign::SiteTaken;
			}
		}
		if (others.size() >= kMaxWorkers) return Assign::TooMany;
		tx.exec("INSERT OR REPLACE INTO worker_site_assignments(worker, sites, assigned_at, assigned_by) VALUES(?,?,?,?)",
			{worker, lapilli::json::stringify(Json(std::vector<std::string>(sites.begin(), sites.end()))), options_.now_ms(), by});
		return Assign::Made;
	});
	reload();
	return result;
}

bool Assignments::unassign(const std::string& worker) {
	const auto changed = store_.write([&](org::Tx& tx) { return tx.exec("DELETE FROM worker_site_assignments WHERE worker=?", {worker}); });
	reload();
	return changed == 1;
}

bool Assignments::serves(const std::string& worker, const std::string& site) {
	const std::lock_guard lock(mutex_);
	const auto found = sites_.find(worker);
	return found != sites_.end() && found->second.contains(site);
}

Json Assignments::view() {
	const auto rows = store_.read([](org::Tx& tx) { return tx.query("SELECT * FROM worker_site_assignments ORDER BY worker"); });
	Json out = Json::array();
	for (const auto& row : rows) {
		out.push_back(Json{{"service", row.at("worker")}, {"route", "gate"}, {"sites", lapilli::json::parse(row.at("sites").get<std::string>())},
			{"assignedAt", shared::format_iso_ms(row.at("assigned_at").get<std::int64_t>())}, {"assignedBy", row.at("assigned_by")}});
	}
	return out;
}

} // namespace concordia::worker_gate
