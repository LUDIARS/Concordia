// Domain: runtime-orchestration
#include "app/cernere_link.hpp"

#include "shared/iso_time.hpp"

#include <filesystem>
#include <iostream>

namespace concordia::app {

std::unique_ptr<web_sso::CernereLink> open_cernere_link(const config::Env& env, const web_sso::WebSsoConfig& config) {
	try {
		const auto path = env.get("CONCORDIA_DB_PATH");
		if (!path) throw std::runtime_error("CONCORDIA_WEB_PUBLIC_HOST without the Cernere credentials needs CONCORDIA_DB_PATH (the link is kept there)");
		const auto given = env.get("CONCORDIA_SECRET_KEY");
		auto key = shared::resolve_secret_key(given ? std::optional<std::string_view>(*given) : std::nullopt, (std::filesystem::current_path() / "concordia.secret.key").string());
		if (!key) throw std::runtime_error("CONCORDIA_WEB_PUBLIC_HOST without the Cernere credentials needs CONCORDIA_SECRET_KEY, CONCORDIA_LOCAL_SECRETS_DIR or concordia.secret.key");
		lapilli::sqlite::OpenOptions options;
		options.create = env.get("CONCORDIA_DB_CREATE") == std::optional<std::string>("1");
		options.wal = true;
		web_sso::CernereLink::Options link;
		link.place = {config.cernere_url, config.public_host, env.get("CONCORDIA_CERNERE_OWNER_ID").value_or("")};
		link.now_ms = shared::now_ms;
        if (const auto approval = env.get("CONCORDIA_CERNERE_SCREEN_APPROVAL")) {
            try { link.screen_approval = lapilli::json::parse_strict(*approval, {{2048, 32, 3}}); }
            catch (...) { throw std::runtime_error("Invalid Cernere screen approval"); }
        }
		link.log = [](const std::string& message) { std::cerr << "concordia: cernere link: " << message << "\n"; };
		auto made = std::make_unique<web_sso::CernereLink>(lapilli::sqlite::Database::open(*path, options), shared::SecretBox(std::move(*key)), std::move(link));
		std::cerr << "concordia: public host " << config.public_host << " is opened by the Cernere login ("
				  << (made->linked() ? "linked" : "not linked yet: only the configured Cernere owner can link it, and nothing else answers from outside until then") << ")\n";
		return made;
	} catch (const std::exception& error) {
		std::cerr << "concordia: cernere link: " << error.what() << "\n";
		return nullptr;
	}
}

} // namespace concordia::app
