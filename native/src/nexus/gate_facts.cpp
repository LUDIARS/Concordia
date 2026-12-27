// Domain: nexus-intake
// @implements spec/feature/nexus-cc-gate-facts.md
#include "nexus/gate_facts.hpp"

#include "shared/iso_time.hpp"
#include "shared/repo_origin.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <charconv>
#include <map>

namespace concordia::nexus {

using lapilli::json::Json;

namespace {

constexpr std::size_t kMaxReference = 300;

bool is_name(std::string_view text) {
	return !text.empty() && std::ranges::all_of(text, [](char c) {
		return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
	});
}

bool is_owner_repo(std::string_view text) {
	const auto slash = text.find('/');
	return slash != std::string_view::npos && is_name(text.substr(0, slash)) && is_name(text.substr(slash + 1));
}

//owner/repo の小文字。その形にならない物 (フォルダの場所など) は nullopt
std::optional<std::string> origin_key(const std::string& raw) {
	const auto origin = lapilli::text::ascii_lower(shared::normalize_repo_origin(raw));
	return is_owner_repo(origin) ? std::optional(origin) : std::nullopt;
}

Json workflows_json(const std::optional<WorkflowRegistry::Copy>& copy) {
	if (!copy) return Json{{"known", false}, {"asOf", nullptr}, {"repositories", Json::array()}};
	std::map<std::string, std::string> found;
	for (const auto& row : copy->repositories) {
		const auto key = origin_key(row.repository);
		if (!key) continue;
		//同じ remote の登録が 2 つ以上あれば、どれが正しいかは分からない
		const auto [at, added] = found.emplace(*key, row.workflow.value_or("revisor"));
		if (!added) at->second = "unknown";
	}
	Json repositories = Json::array();
	for (const auto& [origin, workflow] : found) repositories.push_back(Json{{"origin", origin}, {"workflow", workflow}});
	return Json{{"known", true}, {"asOf", shared::format_iso_ms(copy->read_at_ms)}, {"repositories", std::move(repositories)}};
}

Json projects_json(const std::vector<ProjectFacts>& projects) {
	Json out = Json::array();
	for (const auto& row : projects) {
		const auto origin = row.origin ? origin_key(*row.origin) : std::nullopt;
		out.push_back(Json{{"code", row.code}, {"project", row.project}, {"origin", origin ? Json(*origin) : Json(nullptr)}, {"ddd", row.ddd},
			{"contract", row.contract}, {"tests", row.tests}, {"ontimeTests", row.ontime_tests}, {"confluxFlow", row.conflux_flow}});
	}
	return out;
}

//決まった語だけを通す。設定が無い・知らない語なら null
Json choice(const Json& settings, const char* key, std::initializer_list<std::string_view> values) {
	if (!settings.is_object()) return nullptr;
	const auto it = settings.find(key);
	if (it == settings.end() || !it->is_string()) return nullptr;
	const auto value = it->get<std::string>();
	return std::ranges::find(values, value) == values.end() ? Json(nullptr) : Json(value);
}

Json teams_json(const std::vector<TeamFacts>& teams) {
	Json out = Json::array();
	for (const auto& team : teams) {
		std::vector<std::string> origins;
		for (const auto& raw : team.origins) {
			if (auto key = origin_key(raw)) origins.push_back(std::move(*key));
		}
		std::ranges::sort(origins);
		const auto repeated = std::ranges::unique(origins);
		origins.erase(repeated.begin(), repeated.end());
		const auto settings = lapilli::json::try_parse(team.settings_json).value_or(Json::object());
		out.push_back(Json{{"id", team.id}, {"origins", origins}, {"testPolicy", choice(settings, "test_policy", {"confirm-queue", "custos-unity"})},
			{"worktree", choice(settings, "worktree", {"allowed", "repo-root-only"})}, {"visibility", choice(settings, "visibility", {"public", "private"})}});
	}
	return out;
}

} // namespace

std::optional<WorkflowRegistry::Copy> WorkflowRegistry::read() {
	std::unique_lock lock(mutex_);
	if (reading_) {
		done_.wait(lock, [this] { return !reading_; });
		return last_;
	}
	if (tried_at_ms_ && options_.now_ms() - *tried_at_ms_ < options_.reuse_ms) return last_;
	reading_ = true;
	lock.unlock();
	std::optional<std::vector<RepositoryWorkflow>> loaded;
	try {
		loaded = options_.list();
	} catch (const std::exception&) {
		//読めなかったことは known と asOf に出る。前の写しは残す
	}
	lock.lock();
	const auto now = options_.now_ms();
	tried_at_ms_ = now;
	if (loaded) last_ = Copy{std::move(*loaded), now};
	reading_ = false;
	done_.notify_all();
	return last_;
}

Json gate_facts_json(const GateFactSources& sources) {
	//フォルダの場所で書かれた許可は、この機械の外では意味が無く、場所も出さないので、数だけを伝える
	Json allowlist = Json::array();
	std::int64_t paths = 0;
	for (const auto& entry : sources.main_push_allowlist) {
		if (is_name(entry)) allowlist.push_back(entry);
		else ++paths;
	}
	Json departments = Json::array();
	for (const auto& row : sources.departments) departments.push_back(Json{{"id", row.id}, {"workMode", row.work_mode}});
	Json out{{"schemaVersion", 1}, {"revision", nullptr}, {"workflows", workflows_json(sources.workflows)}, {"projects", projects_json(sources.projects)}, {"teams", teams_json(sources.teams)},
		{"departments", std::move(departments)}, {"mainPushAllowlist", std::move(allowlist)}, {"mainPushAllowlistPaths", paths},
		{"strongImplModels", sources.strong_impl_models}};
	auto timeless = out;
	timeless["workflows"].erase("asOf");
	out["revision"] = lapilli::crypto::sha256_hex(lapilli::json::stringify(timeless));
	return out;
}

std::optional<PrReference> parse_pr_reference(const std::string& text) {
	if (text.empty() || text.size() > kMaxReference) return std::nullopt;
	if (std::ranges::any_of(text, [](char c) { return static_cast<unsigned char>(c) <= 0x20 || c == 0x7f; })) return std::nullopt;
	PrReference out{std::nullopt, text};
	const auto github = [&](std::string_view origin, std::string_view digits) {
		std::int64_t number = 0;
		const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), number);
		if (is_owner_repo(origin) && parsed.ec == std::errc() && parsed.ptr == digits.data() + digits.size() && number > 0) {
			out.github = PrReference::Github{std::string(origin), number};
		}
	};
	constexpr std::string_view host = "https://github.com/";
	constexpr std::string_view pull = "/pull/";
	const std::string_view view = text;
	if (view.starts_with(host)) {
		const auto rest = view.substr(host.size());
		if (const auto at = rest.find(pull); at != std::string_view::npos) github(rest.substr(0, at), rest.substr(at + pull.size()));
		//URL は Revisor の ID ではない
		if (!out.github) return std::nullopt;
	} else if (const auto at = view.find('#'); at != std::string_view::npos) {
		github(view.substr(0, at), view.substr(at + 1));
	}
	return out;
}

std::string pr_merge_state(const std::optional<std::string>& status) {
	if (!status || status->empty() || *status == "unknown") return "unknown";
	return *status == "merged" ? "merged" : "unmerged";
}

} // namespace concordia::nexus
