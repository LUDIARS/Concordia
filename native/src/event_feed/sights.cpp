// Domain: event-feed
// @spec 出来事の一覧 / 4. 台帳
// 過去の残っていない物 (走行・サービス・Revisor の PR) の、前に見た様子との差から出来事を作る。
// 覚えていない物を初めて見た時は、前からそうだったのかもしれないので、様子だけを覚える。
#include "event_feed/ledger.hpp"

#include "event_feed/turn.hpp"
#include "shared/iso_time.hpp"

#include <algorithm>
#include <set>

namespace concordia::event_feed {

namespace {

constexpr std::int64_t kHourMs = 60LL * 60 * 1000;
constexpr const char* kLive = "live";
constexpr const char* kOver = "over";

bool over(const nexus::Observation& seen) { return seen.state == "ended" || seen.state == "archived"; }

Event session_event(const char* kind, const std::string& site, const std::string& run, std::int64_t at) {
	return {.key = std::string(kind) + "/" + site + "/" + run + "/" + std::to_string(at), .kind = kind, .origin = Origin::nexus, .at = at, .exact = false, .site = site, .project = {}, .subject = run, .detail = Json::object()};
}

} // namespace

void Ledger::observe_sessions(const std::string& site, const nexus::ObservationReport& report, const std::vector<std::string>& ignored, std::int64_t now_ms) {
	turn(now_ms, [&](Turn& turn) {
		const auto head = "run:" + site + "/";
		const auto site_mark = "site:" + site;
		const bool known_site = turn.mark(site_mark).has_value();
		std::set<std::string> listed;
		for (const auto& seen : report.observations) {
			const auto& run = seen.native_session_id;
			listed.insert(run);
			if (seen.state == "unknown" || std::ranges::find(ignored, run) != ignored.end()) continue;
			const auto before = turn.mark(head + run);
			const std::string now_is = over(seen) ? kOver : kLive;
			if (before && before->value == now_is) {
				//続いている印を、掃除で消さない
				if (turn.now - before->touched_at >= kHourMs) turn.set(head + run, now_is);
				continue;
			}
			turn.set(head + run, now_is);
			//終わった後で初めて届いた走行は、いつの物か分からないので出さない
			if (!known_site || (!before && over(seen))) continue;
			auto event = session_event(over(seen) ? "session.ended" : "session.started", site, run, std::min(shared::parse_iso_ms(seen.observed_at).value_or(now_ms), now_ms));
			event.project = seen.project_key;
			event.detail["provider"] = seen.provider;
			event.detail["environment"] = seen.environment;
			if (over(seen)) event.detail["result"] = seen.state;
			else if (before) event.detail["resumed"] = true;
			turn.add(std::move(event));
		}
		if (!known_site) turn.set(site_mark, "known");
		if (!report.complete) return;
		for (const auto& [run, mark] : turn.marks(head)) {
			if (listed.contains(run)) continue;
			turn.drop(head + run);
			if (mark.value != kLive) continue;
			auto event = session_event("session.ended", site, run, now_ms);
			event.detail["result"] = "gone";	//全部の一覧から消えた
			turn.add(std::move(event));
		}
	});
}

void Ledger::forget_site(const std::string& site) {
	(void)store_.write([&](org::Tx& tx) {
		const auto head = "run:" + site + "/";
		tx.exec("DELETE FROM event_feed_marks WHERE name=? OR substr(name, 1, length(?))=?", {"site:" + site, head, head});
		return tx.exec("DELETE FROM event_feed WHERE origin=? AND site_id=?", {std::string(rule_of(Origin::nexus).name), site});
	});
}

void Ledger::observe_services(Origin by, const std::vector<ServiceSight>& sights, std::int64_t now_ms) {
	turn(now_ms, [&](Turn& turn) {
		for (const auto& seen : sights) {
			if (!seen.up) continue;
			const auto place = std::string(rule_of(by).name) + ":" + seen.site + "/" + seen.code;
			const std::string now_is = *seen.up ? "up" : "down";
			const auto before = turn.mark("service:" + place);
			if (before && before->value == now_is) continue;
			turn.set("service:" + place, now_is);
			if (!before || seen.quiet) continue;
			const std::string kind = *seen.up ? "service.recovered" : by == Origin::hub ? "service.unreachable" : "service.stopped";
			turn.add({.key = kind + "/" + place + "/" + std::to_string(seen.at), .kind = kind, .origin = by, .at = seen.at, .exact = false, .site = seen.site.empty() ? std::nullopt : std::optional(seen.site), .project = {}, .subject = seen.code,
				.detail = {{"name", seen.name}}});
		}
	});
}

void Ledger::observe_reviews(const std::vector<pr::LocalPr>& prs, std::int64_t now_ms) {
	turn(now_ms, [&](Turn& turn) {
		std::set<std::string> open;
		for (auto& [id, mark] : turn.marks("pr:")) open.insert(id);
		for (const auto& pr : prs) {
			const bool was_open = open.contains(pr.id);
			if (pr.status != "merged") {
				if (pr.status == "open" && !was_open) turn.set("pr:" + pr.id, "open");
				if (pr.status == "closed" && was_open) turn.drop("pr:" + pr.id);
				continue;
			}
			//開いている所を見ていない PR は、この台帳より後に出た物だけ。一覧には、ずっと前の PR も並ぶ
			const auto created = shared::parse_iso_ms(pr.created_at);
			if (!was_open && (!created || *created < std::max(turn.born, turn.cutoff))) continue;
			if (was_open) turn.drop("pr:" + pr.id);
			turn.add({.key = "pr.merged/revisor/" + pr.id, .kind = "pr.merged", .origin = Origin::revisor, .at = shared::parse_iso_ms(pr.updated_at).value_or(now_ms), .exact = false, .site = {}, .project = repository_name(pr.repository), .subject = pr.id,
				.detail = {{"repository", pr.repository}, {"number", static_cast<std::int64_t>(pr.number)}, {"base", pr.base_ref}, {"title", org::or_null(safe_title(pr.title))}}});
		}
	});
}

} // namespace concordia::event_feed
