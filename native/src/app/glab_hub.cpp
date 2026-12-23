#include "app/glab_hub.hpp"

#include "shared/iso_time.hpp"
#include "shared/text.hpp"
#include "unity_hub/spec_draft.hpp"
#include "unity_hub/token_command.hpp"

#include <lapilli/crypto.hpp>

namespace concordia::app {

namespace {

//消した行の旧いページを WAL に残さない
void truncate_wal(const std::filesystem::path& path) {
	auto db = lapilli::sqlite::Database::open(path.string());
	retention::wal_checkpoint(db, "TRUNCATE");
}

} // namespace

GlabHub::GlabHub(const config::Env& env, const std::filesystem::path& directory, bool enabled, std::function<void(const std::string&)> warn) : warn_(std::move(warn)) {
	try {
		config_ = unity_hub::load_config(env, directory);
	} catch (const std::exception& error) {
		if (enabled) throw;
		warn_(std::string("glabUnityHub config could not be read: ") + error.what());
	}
	if (!enabled) return;
	if (!config_->guild_id) throw std::runtime_error("CONCORDIA_GLAB_UNITY_HUB=1 needs glabUnityHub.guildId (or GLAB_UNITY_HUB_GUILD_ID)");
	store_ = unity_hub::HubStore::open(config_->db_path, true, shared::now_ms, warn_);
}

std::unique_ptr<unity_hub::HubStore> GlabHub::open_existing() const {
	if (!config_) throw std::runtime_error("glabUnityHub config could not be read");
	return unity_hub::HubStore::open(config_->db_path, false, shared::now_ms, warn_);
}

notify::SlashCommand GlabHub::command() const {
	return unity_hub::token_command(std::make_shared<unity_hub::TokenDesk>(
		unity_hub::TokenDesk::Deps{store_.get(), guild_id(), shared::now_ms, shared::random_uuid, [](std::size_t size) { return lapilli::crypto::random_bytes(size); }}));
}

http::GithubWebhookDeps GlabHub::webhook(settings::ConfigTables* tables, const config::Env* env) const {
	http::GithubWebhookDeps out;
	if (!enabled()) return out;
	out.tables = tables;
	out.env = env;
	out.log = warn_;
	out.on_pull_request = [store = store_, repos = config_->spec_repos](const std::string& repo, const lapilli::Json& payload) {
		if (const auto pr = unity_hub::pull_request_for_draft(repo, payload, repos)) store->enqueue_job(*pr);
	};
	return out;
}

retention::SideStore GlabHub::sweep_store() const {
	return {"glab-unity-hub", [this]() -> std::optional<retention::SideStoreSweep> {
				std::shared_ptr<unity_hub::HubStore> store = open_existing();
				if (!store) return std::nullopt;
				retention::SideStoreSweep out;
				for (const auto& step : unity_hub::HubStore::cleanup_steps()) {
					out.steps.push_back({step.name, [days = step.days](const retention::RetentionPolicy&) { return days; },
						[store, &step](std::int64_t cutoff_ms, std::int64_t limit) { return store->clean(step, cutoff_ms, limit); }});
				}
				out.finish = [path = config_->db_path] { truncate_wal(path); };
				return out;
			}};
}

http::PersonSideStore GlabHub::person_store() const {
	return {{"glab_unity_tokens", "glab_unity_audit", "glab_unity_spec_drafts"},
		[this](const std::string& user_id) {
			const auto store = open_existing();
			return store ? store->export_person(user_id) : lapilli::Json(nullptr);
		},
		[this](const std::string& user_id) {
			const auto store = open_existing();
			if (!store) return lapilli::Json(nullptr);
			auto counts = store->erase_person(user_id);
			try {
				truncate_wal(config_->db_path);
			} catch (const std::exception&) {
				//消した行は消えている。切り詰めは夜の掃除がもう一度する
			}
			return counts;
		}};
}

} // namespace concordia::app
