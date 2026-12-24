// Domain: configuration
#include "settings/github_config.hpp"

#include "shared/repo_origin.hpp"

#include <lapilli/js_math.hpp>
#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::settings {

namespace {

constexpr const char* kSecretKey = "webhook_secret_enc";
constexpr double kDefaultPollMin = 5;

std::string secret_key(const std::optional<std::string>& repo) {
	if (!repo) return kSecretKey;
	return std::string(kSecretKey) + ":" + lapilli::text::ascii_lower(shared::normalize_repo_origin(*repo));
}

std::optional<std::string> non_blank(std::optional<std::string> value) {
	if (value && lapilli::text::js_trim(*value).empty()) value.reset();
	return value;
}

} // namespace

std::vector<std::string> parse_actor_list(const std::optional<std::string>& raw) {
	const auto trimmed = lapilli::text::js_trim(raw.value_or(""));
	std::vector<std::string> entries;
	if (trimmed.starts_with('[')) {
		//信頼する人の一覧なので、壊れた値から名前を推測しない
		const auto parsed = lapilli::json::try_parse(trimmed);
		const bool strings = parsed && parsed->is_array() && std::all_of(parsed->begin(), parsed->end(), [](const auto& item) { return item.is_string(); });
		if (strings) entries = parsed->get<std::vector<std::string>>();
	} else {
		std::size_t start = 0;
		while (start <= trimmed.size()) {
			const auto end = std::min(trimmed.find_first_of(" \t\r\n\v\f,;", start), trimmed.size());
			entries.push_back(trimmed.substr(start, end - start));
			start = end + 1;
		}
	}
	std::vector<std::string> out;
	for (const auto& entry : entries) {
		auto login = lapilli::text::ascii_lower(lapilli::text::js_trim(entry));
		if (login.empty() || login == "*" || std::find(out.begin(), out.end(), login) != out.end()) continue;
		out.push_back(std::move(login));
	}
	return out;
}

std::optional<std::string> GithubConfig::text(const char* key, const char* env_name) const {
	auto stored = lapilli::text::js_trim(reader_.get(SettingStore::Meta, key).value_or(""));
	if (!stored.empty()) return stored;
	return env_.get(env_name);
}

std::vector<std::string> GithubConfig::trusted_actors() const {
	return parse_actor_list(text("github.trusted_actors", "CONCORDIA_GITHUB_TRUSTED_ACTORS"));
}

double GithubConfig::poll_interval_min() const {
	const auto raw = text("github.poll_interval_min", "CONCORDIA_GITHUB_POLL_MIN");
	const double minutes = raw ? lapilli::js_math::js_to_number(*raw) : kDefaultPollMin;
	if (!std::isfinite(minutes) || minutes < 1) return kDefaultPollMin;
	return std::min(minutes, 1440.0);
}

std::optional<std::string> GithubConfig::webhook_secret() const {
	return non_blank(reader_.get(SettingStore::Github, kSecretKey));
}

std::optional<std::string> GithubConfig::repo_webhook_secret(const std::string& repo_origin) const {
	return non_blank(reader_.get(SettingStore::Github, secret_key(repo_origin)));
}

bool GithubConfig::has_repo_webhook_secret(const std::string& repo_origin) const {
	try {
		return repo_webhook_secret(repo_origin).has_value();
	} catch (const ConfigTableError&) {
		//復号できなくても、行があることは分かる
		return true;
	}
}

void set_github_webhook_secret(ConfigOps& ops, const std::optional<std::string>& repo, const std::string& secret) {
	ops.set(SettingStore::Github, secret_key(repo), lapilli::text::js_trim(secret));
}

void clear_github_webhook_secret(ConfigOps& ops, const std::optional<std::string>& repo) { ops.remove(SettingStore::Github, secret_key(repo)); }

} // namespace concordia::settings
