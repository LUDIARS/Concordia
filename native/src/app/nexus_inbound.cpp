// Domain: runtime-orchestration
#include "app/nexus_inbound.hpp"

#include "dictionary/memories.hpp"
#include "shared/iso_time.hpp"

#include <charconv>
#include <chrono>
#include <stdexcept>
#include <utility>

namespace concordia::app {

namespace {

constexpr std::int64_t kMaxKeepDays = 3650;

std::int64_t read_days(const config::Env& env, const char* name, std::int64_t fallback) {
	const auto raw = env.get(name);
	if (!raw) return fallback;
	const auto text = config::trim(*raw);
	std::int64_t days = 0;
	const auto parsed = std::from_chars(text.data(), text.data() + text.size(), days);
	if (parsed.ec != std::errc() || parsed.ptr != text.data() + text.size() || days < 1 || days > kMaxKeepDays) {
		throw std::invalid_argument(std::string(name) + " must be an integer 1.." + std::to_string(kMaxKeepDays));
	}
	return days;
}

} // namespace

NexusInboundOptions read_nexus_inbound_options(const config::Env& env) {
	NexusInboundOptions out;
	out.hook_log = config::read_switch(env, "CONCORDIA_NEXUS_HOOK_LOG");
	out.hook_log_days = read_days(env, "CONCORDIA_NEXUS_HOOK_LOG_RETENTION_DAYS", out.hook_log_days);
	out.work = config::read_switch(env, "CONCORDIA_NEXUS_WORK");
	out.work_days = read_days(env, "CONCORDIA_NEXUS_WORK_RETENTION_DAYS", out.work_days);
	out.work_org_details = config::read_switch(env, "CONCORDIA_NEXUS_WORK_ORG_DETAILS");
	out.proposals = config::read_switch(env, "CONCORDIA_NEXUS_PROPOSALS");
	out.proposal_days = read_days(env, "CONCORDIA_NEXUS_PROPOSALS_RETENTION_DAYS", out.proposal_days);
	return out;
}

NexusInbound::NexusInbound(NexusInboundOptions options, OpenDb open, Log log) : options_(options), open_(std::move(open)), log_(std::move(log)) {
	if (!open_) {
		for (const auto& [name, on] : {std::pair{"CONCORDIA_NEXUS_HOOK_LOG", options_.hook_log}, std::pair{"CONCORDIA_NEXUS_WORK", options_.work},
				 std::pair{"CONCORDIA_NEXUS_PROPOSALS", options_.proposals}}) {
			if (on) throw std::runtime_error(std::string(name) + "=1 needs CONCORDIA_DB_PATH");
		}
		return;
	}
	hook_log_ = std::make_unique<nexus::HookLogStore>(open_(), options_.hook_log_days);
	work_ = std::make_unique<nexus::WorkStore>(open_(), options_.work_days);
	sweeper_ = std::make_unique<shared::Periodic>("nexus inbound sweep", std::chrono::hours(1), [this] { sweep(); }, log_, true);
}

void NexusInbound::connect(http::RouteDeps& deps) {
	deps.hook_log = {deps.nexus.sites, hook_log_.get(), options_.hook_log, deps.nexus.owners, deps.nexus.now_ms};
	deps.work = {deps.nexus.sites, {work_.get(), deps.nexus.owners, deps.monitor.sites, deps.nexus.now_ms, options_.work_org_details}, options_.work};
	const std::string needs = deps.nexus.sites ? "" : "; receiving needs CONCORDIA_FEDERATION_LISTEN=1";
	if (options_.hook_log) log_("nexus hook log on (POST /v1/nexus/hooks, kept " + std::to_string(options_.hook_log_days) + " days" + needs + ")");
	if (options_.work) {
		log_("nexus work reports on (POST /v1/nexus/work, kept " + std::to_string(options_.work_days) + " days, organization view shows " +
			(options_.work_org_details ? "titles and site names" : "counts only") + needs + ")");
	}
	connect_proposals(deps);
	if (work_ && deps.federation_sites.disconnect_site) {
		//失効した拠点の作業を残さない (観測と同じ)
		deps.federation_sites.disconnect_site = [this, before = std::move(deps.federation_sites.disconnect_site)](const std::string& site_id) {
			before(site_id);
			work_->forget(site_id);
		};
	}
}

void NexusInbound::connect_proposals(http::RouteDeps& deps) {
	auto* dictionary = deps.dictionary.store;
	auto* sharing = deps.sharing.store;
	if (options_.proposals && (!open_ || !dictionary || !sharing)) throw std::runtime_error("CONCORDIA_NEXUS_PROPOSALS=1 needs CONCORDIA_MODE=org and CONCORDIA_DB_PATH");
	auto& routes = deps.change_proposals;
	routes.sites = deps.nexus.sites;
	routes.org_mode = deps.dictionary.org_mode;
	routes.enabled = options_.proposals;
	routes.dictionary_write_enabled = deps.dictionary.write_enabled;
	routes.owners = deps.nexus.owners;
	routes.now_ms = deps.nexus.now_ms;
	routes.new_id = deps.nexus.new_id;
	if (!open_ || !dictionary || !sharing) return;
	auto memories = open_();
	dictionary::ensure_memories_schema(memories);
	memories_ = std::make_unique<org::Store>(std::move(memories));
	dictionary_ = std::make_unique<ProposalDictionary>(*dictionary, *memories_, *sharing, deps.dictionary.clock);
	proposals_ = std::make_unique<nexus::ProposalStore>(open_(), options_.proposal_days);
	review_ = std::make_unique<nexus::ProposalReview>(*proposals_, *dictionary_);
	routes.store = proposals_.get();
	routes.review = review_.get();
	routes.dictionary = dictionary_.get();
	routes.memories = memories_.get();
	if (!options_.proposals) return;
	log_(std::string("nexus proposals on (POST /v1/nexus/proposals, decided at /v1/dictionary-proposals with the admin token") +
		(deps.dictionary.write_enabled ? "" : "; accepting needs CONCORDIA_ORG_WRITE=1") + (deps.nexus.sites ? "" : "; receiving needs CONCORDIA_FEDERATION_LISTEN=1") + ")");
}

void NexusInbound::start() {
	if (sweeper_) sweeper_->start();
}
void NexusInbound::stop() {
	if (sweeper_) sweeper_->stop();
}

void NexusInbound::sweep() {
	const auto now = shared::now_ms();
	if (const auto removed = hook_log_->sweep(now); removed > 0) log_("nexus hook log: 保存期間を過ぎた " + std::to_string(removed) + " 件を消しました");
	if (const auto removed = work_->sweep(now); removed > 0) log_("nexus work: 保存期間を過ぎた " + std::to_string(removed) + " 件を消しました");
	if (!proposals_) return;
	if (const auto removed = proposals_->sweep(now); removed > 0) log_("nexus proposals: 決まってから保存期間を過ぎた " + std::to_string(removed) + " 件を消しました");
}

} // namespace concordia::app
