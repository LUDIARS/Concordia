// Domain: taskflow
// Actio の紐付け (TS 版 actio-binding.ts ほかの写し)。説明は binding.hpp。
#include "actio/binding.hpp"

#include "actio/failure.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <regex>
#include <set>

namespace concordia::actio {

namespace {

const char* const kInvalidBindings = "Invalid CONCORDIA_ACTIO_TASK_BINDINGS";

bool is_sep(char c, bool windows) { return c == '/' || (windows && c == '\\'); }

//node の path の normalizeString (posix は / だけ、win32 は / と \ を区切りにし \ で繋ぐ)
std::string normalize_string(const std::string& path, bool allow_above_root, bool windows) {
	const char separator = windows ? '\\' : '/';
	std::string res;
	long long last_segment_length = 0;
	long long last_slash = -1;
	int dots = 0;
	char code = 0;
	const auto len = static_cast<long long>(path.size());
	for (long long i = 0; i <= len; ++i) {
		if (i < len) code = path[static_cast<std::size_t>(i)];
		else if (is_sep(code, windows)) break;
		else code = '/';
		if (is_sep(code, windows)) {
			if (last_slash == i - 1 || dots == 1) {
				//何もしない
			}
			else if (dots == 2) {
				if (res.size() < 2 || last_segment_length != 2 || res.back() != '.' || res[res.size() - 2] != '.') {
					if (res.size() > 2) {
						const auto index = res.rfind(separator);
						if (index == std::string::npos) {
							res.clear();
							last_segment_length = 0;
						}
						else {
							res.resize(index);
							const auto previous = res.rfind(separator);
							last_segment_length = static_cast<long long>(res.size()) - 1
								- (previous == std::string::npos ? -1 : static_cast<long long>(previous));
						}
						last_slash = i;
						dots = 0;
						continue;
					}
					if (!res.empty()) {
						res.clear();
						last_segment_length = 0;
						last_slash = i;
						dots = 0;
						continue;
					}
				}
				if (allow_above_root) {
					res += res.empty() ? std::string("..") : std::string(1, separator) + "..";
					last_segment_length = 2;
				}
			}
			else {
				const auto segment = path.substr(static_cast<std::size_t>(last_slash + 1), static_cast<std::size_t>(i - last_slash - 1));
				if (!res.empty()) res += std::string(1, separator) + segment;
				else res = segment;
				last_segment_length = i - last_slash - 1;
			}
			last_slash = i;
			dots = 0;
		}
		else if (code == '.' && dots != -1) ++dots;
		else dots = -1;
	}
	return res;
}

std::string posix_normalize(const std::string& path) {
	if (path.empty()) return ".";
	const bool absolute = path.front() == '/';
	const bool trailing = path.back() == '/';
	std::string result = normalize_string(path, !absolute, false);
	if (result.empty()) {
		if (absolute) return "/";
		return trailing ? "./" : ".";
	}
	if (trailing) result += '/';
	return absolute ? "/" + result : result;
}

bool drive_letter(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

//node の path.win32.normalize (\\?\ の装置パス・予約名の扱いは写していない。repositoryKey が通すのは絶対パスだけ)
std::string win32_normalize(const std::string& path) {
	const auto len = path.size();
	if (len == 0) return ".";
	std::size_t root_end = 0;
	std::optional<std::string> device;
	bool absolute = false;
	const char code = path[0];
	if (len == 1) return code == '/' ? "\\" : path;
	if (is_sep(code, true)) {
		absolute = true;
		if (is_sep(path[1], true)) {
			std::size_t j = 2;
			std::size_t last = j;
			while (j < len && !is_sep(path[j], true)) ++j;
			if (j < len && j != last) {
				const auto first_part = path.substr(last, j - last);
				last = j;
				while (j < len && is_sep(path[j], true)) ++j;
				if (j < len && j != last) {
					last = j;
					while (j < len && !is_sep(path[j], true)) ++j;
					if (j == len) return "\\\\" + first_part + "\\" + path.substr(last) + "\\";
					if (j != last) {
						device = "\\\\" + first_part + "\\" + path.substr(last, j - last);
						root_end = j;
					}
				}
			}
		}
		else root_end = 1;
	}
	else if (drive_letter(code) && path[1] == ':') {
		device = path.substr(0, 2);
		root_end = 2;
		if (len > 2 && is_sep(path[2], true)) {
			absolute = true;
			root_end = 3;
		}
	}
	std::string tail = root_end < len ? normalize_string(path.substr(root_end), !absolute, true) : std::string();
	if (tail.empty() && !absolute) tail = ".";
	if (!tail.empty() && is_sep(path[len - 1], true)) tail += '\\';
	if (!device) return absolute ? "\\" + tail : tail;
	return absolute ? *device + "\\" + tail : *device + tail;
}

bool posix_absolute(const std::string& value) { return !value.empty() && value.front() == '/'; }
bool win32_absolute(const std::string& value) {
	if (value.empty()) return false;
	if (is_sep(value[0], true)) return true;
	return value.size() > 2 && drive_letter(value[0]) && value[1] == ':' && is_sep(value[2], true);
}

bool non_empty_string(const lapilli::Json& value) { return value.is_string() && !value.get<std::string>().empty(); }

//zod の Binding (strict)。形が違えば nullopt
std::optional<Binding> parse_binding(const lapilli::Json& item) {
	static const std::set<std::string> keys{"repoPath", "project", "projectId", "ownerId", "authMode", "tokenEnv", "subsidiaryId", "teamId"};
	static const std::regex token_env("^[A-Z][A-Z0-9_]*$");
	if (!item.is_object()) return std::nullopt;
	for (const auto& [key, value] : item.items()) {
		(void)value;
		if (!keys.contains(key)) return std::nullopt;
	}
	Binding binding;
	for (const auto& [key, target] : {std::pair<const char*, std::string*>{"repoPath", &binding.repo_path},
			 {"project", &binding.project}, {"projectId", &binding.project_id}, {"ownerId", &binding.owner_id}}) {
		const auto found = item.find(key);
		if (found == item.end() || !non_empty_string(*found)) return std::nullopt;
		*target = found->get<std::string>();
	}
	if (binding.owner_id == "anonymous") return std::nullopt;
	if (const auto mode = item.find("authMode"); mode != item.end()) {
		if (!mode->is_string()) return std::nullopt;
		const auto text = mode->get<std::string>();
		if (text != "bearer" && text != "loopback" && text != "service") return std::nullopt;
		binding.auth_mode = text;
	}
	if (const auto env = item.find("tokenEnv"); env != item.end()) {
		if (!env->is_string() || !std::regex_match(env->get<std::string>(), token_env)) return std::nullopt;
		binding.token_env = env->get<std::string>();
	}
	for (const auto& [key, target] : {std::pair<const char*, std::optional<std::string>*>{"subsidiaryId", &binding.subsidiary_id},
			 {"teamId", &binding.team_id}}) {
		const auto found = item.find(key);
		if (found == item.end() || found->is_null()) continue;
		if (!non_empty_string(*found)) return std::nullopt;
		*target = found->get<std::string>();
	}
	if (binding.service()) {
		if (binding.owner_id != kServiceOwner || binding.token_env || binding.subsidiary_id || !binding.team_id) return std::nullopt;
		return binding;
	}
	const bool local = binding.local();
	const bool invalid = local ? binding.token_env.has_value() || binding.owner_id != "actio-local" || binding.subsidiary_id.has_value()
							   : !binding.token_env.has_value();
	if (invalid) return std::nullopt;
	return binding;
}

lapilli::Json nullable(const std::optional<std::string>& value) { return value ? lapilli::Json(*value) : lapilli::Json(nullptr); }

} // namespace

Binding local_access() {
	Binding binding;
	binding.owner_id = "actio-local";
	binding.auth_mode = "loopback";
	return binding;
}

lapilli::Json binding_json(const Binding& binding) {
	lapilli::Json out = lapilli::Json::object();
	out["repoPath"] = binding.repo_path;
	out["project"] = binding.project;
	out["projectId"] = binding.project_id;
	out["ownerId"] = binding.owner_id;
	if (binding.auth_mode) out["authMode"] = *binding.auth_mode;
	if (binding.token_env) out["tokenEnv"] = *binding.token_env;
	out["subsidiaryId"] = nullable(binding.subsidiary_id);
	out["teamId"] = nullable(binding.team_id);
	if (binding.team_candidates) out["teamCandidates"] = *binding.team_candidates;
	return out;
}

std::vector<Binding> read_bindings(const RawEnv& env) {
	lapilli::Json value;
	try {
		if (const auto raw = env("CONCORDIA_ACTIO_TASK_BINDINGS")) {
			value = lapilli::json::parse(*raw);
		}
		else {
			const auto config = env("EXCUBITOR_SERVICE_CONFIG_JSON");
			if (!config) return {};
			const auto parsed = lapilli::json::parse(*config);
			if (!parsed.is_object()) throw ActioError("not an object");
			const auto found = parsed.find("actioTaskBindings");
			if (found == parsed.end()) return {};
			value = *found;
		}
	}
	catch (const std::exception&) {
		throw ActioError("CONCORDIA_ACTIO_TASK_BINDINGS is required and must be JSON");
	}
	if (!value.is_array()) throw ActioError(kInvalidBindings);
	std::vector<Binding> bindings;
	for (const auto& item : value) {
		auto binding = parse_binding(item);
		if (!binding) throw ActioError(kInvalidBindings);
		bindings.push_back(std::move(*binding));
	}
	//1 つの Actio が、同時にローカルモードと公開モードになることはない
	if (std::ranges::any_of(bindings, &Binding::service) && std::ranges::any_of(bindings, &Binding::local)) throw ActioError(kInvalidBindings);
	std::set<std::string> identities;
	for (const auto& binding : bindings) {
		if (!is_absolute_path(binding.repo_path)) throw ActioError("Actio binding repoPath must be absolute");
		if (binding.subsidiary_id && !binding.team_id) throw ActioError("Subsidiary Actio binding requires teamId");
		const auto identity = binding.project_id + std::string(1, '\0') + binding.owner_id + std::string(1, '\0') + binding.team_id.value_or("");
		if (!identities.insert(identity).second) throw ActioError("Duplicate Actio project ownership binding");
	}
	return bindings;
}

bool is_absolute_path(const std::string& value) { return posix_absolute(value) || win32_absolute(value); }

std::string repository_key(const std::string& value) {
	const bool windows = win32_absolute(value) && !posix_absolute(value);
	std::string result;
	if (windows) result = win32_normalize(value);
	else {
		std::string slashed = value;
		std::replace(slashed.begin(), slashed.end(), '\\', '/');
		result = posix_normalize(slashed);
	}
	std::replace(result.begin(), result.end(), '\\', '/');
	while (!result.empty() && result.back() == '/') result.pop_back();
	return windows ? lapilli::text::ascii_lower(result) : result;
}

bool matches_scope(const std::string& project, const std::string& repo_path, const std::optional<BindingScope>& scope) {
	if (!scope) return true;
	if (scope->kind == BindingScope::Kind::RepoPath) return repository_key(repo_path) == repository_key(scope->value);
	return lapilli::text::ascii_lower(project) == lapilli::text::ascii_lower(scope->value);
}

std::vector<ActioProject> parse_actio_projects(const lapilli::Json& body) {
	const auto invalid = [] { return ActioError("Invalid Actio project list response"); };
	if (!body.is_object()) throw invalid();
	const auto projects = body.find("projects");
	if (projects == body.end() || !projects->is_array()) throw invalid();
	std::vector<ActioProject> out;
	std::set<std::string> codes;
	for (const auto& item : *projects) {
		if (!item.is_object()) throw invalid();
		const auto code = item.find("code");
		const auto name = item.find("name");
		const auto teams = item.find("teamIds");
		if (code == item.end() || !non_empty_string(*code) || name == item.end() || !non_empty_string(*name)
			|| teams == item.end() || !teams->is_array()) {
			throw invalid();
		}
		ActioProject project{code->get<std::string>(), name->get<std::string>(), {}};
		for (const auto& team : *teams) {
			if (!non_empty_string(team)) throw invalid();
			project.team_ids.push_back(team.get<std::string>());
		}
		out.push_back(std::move(project));
	}
	for (const auto& project : out) codes.insert(project.code);
	if (codes.size() != out.size()) throw ActioError("Actio project registration is ambiguous");
	return out;
}

std::vector<Binding> merge_project_bindings(const std::vector<Binding>& configured, const std::vector<RepositoryProject>& repositories,
	const std::vector<ActioProject>& registered, const std::optional<BindingScope>& scope) {
	std::vector<Binding> result;
	for (const auto& binding : configured) {
		if (matches_scope(binding.project, binding.repo_path, scope)) result.push_back(binding);
	}
	for (const auto& repo : repositories) {
		if (!matches_scope(repo.project, repo.repo_path, scope)) continue;
		//明示の紐付けは (scope の外でも) 全部見る: ラベルが違っても発見をやり直さない
		const auto repo_key = repository_key(repo.repo_path);
		if (std::any_of(configured.begin(), configured.end(), [&](const Binding& binding) {
				return !binding.subsidiary_id && repository_key(binding.repo_path) == repo_key;
			})) {
			continue;
		}
		std::vector<const ActioProject*> matches;
		for (const auto& project : registered) {
			if (project.code == repo.code) matches.push_back(&project);
		}
		if (matches.size() > 1) throw ActioError("Actio project registration is ambiguous");
		if (matches.empty()) continue;
		const auto& team_ids = matches[0]->team_ids;
		Binding binding = local_access();
		binding.repo_path = repo.repo_path;
		binding.project = repo.project;
		binding.project_id = repo.code;
		if (team_ids.size() == 1) binding.team_id = team_ids[0];
		if (team_ids.size() > 1) binding.team_candidates = team_ids;
		const auto key = repository_key(binding.repo_path);
		if (std::any_of(result.begin(), result.end(), [&](const Binding& other) {
				return repository_key(other.repo_path) == key && !other.subsidiary_id;
			})) {
			throw ActioError("Actio project registration is ambiguous");
		}
		if (std::any_of(result.begin(), result.end(), [&](const Binding& other) {
				return other.project_id == binding.project_id && other.owner_id == binding.owner_id && other.team_id == binding.team_id;
			})) {
			throw ActioError("Duplicate Actio project ownership binding");
		}
		result.push_back(std::move(binding));
	}
	return result;
}

BindingReader::BindingReader(std::vector<Binding> configured, std::function<std::vector<RepositoryProject>()> repositories,
	std::function<std::vector<ActioProject>()> registered)
	: configured_(std::move(configured)), repositories_(std::move(repositories)), registered_(std::move(registered)) {}

std::vector<Binding> BindingReader::operator()(const std::optional<BindingScope>& scope) const {
	//明示の bearer (かサービス) だけの配置を、ローカルの配置へ変えない
	if (!configured_.empty() && std::none_of(configured_.begin(), configured_.end(), [](const Binding& binding) { return binding.local(); })) {
		std::vector<Binding> result;
		for (const auto& binding : configured_) {
			if (matches_scope(binding.project, binding.repo_path, scope)) result.push_back(binding);
		}
		return result;
	}
	const auto repositories = repositories_();
	return merge_project_bindings(configured_, repositories, registered_(), scope);
}

CachedProjects::CachedProjects(std::function<std::vector<ActioProject>()> load, std::function<std::int64_t()> now, std::int64_t ttl_ms)
	: load_(std::move(load)), now_(std::move(now)), ttl_ms_(ttl_ms) {}

std::vector<ActioProject> CachedProjects::operator()() {
	//1 本の鍵で読み込みごと直列にする (同時の読み手は先の取得の結果を使う = TS 版の inFlight の共有)
	std::lock_guard lock(mutex_);
	if (cached_ && now_() - cached_at_ < ttl_ms_) return *cached_;
	const auto started = now_();
	auto value = load_();
	cached_ = value;
	cached_at_ = started;
	return value;
}

TeamSelectionError::TeamSelectionError(std::vector<std::string> candidates)
	: std::runtime_error("Actio team is not registered for the project"), candidates_(std::move(candidates)) {}

std::vector<std::string> binding_team_candidates(const Binding& binding) {
	if (binding.team_id) return {*binding.team_id};
	return binding.team_candidates.value_or(std::vector<std::string>{});
}

namespace {
bool candidate(const Binding& binding, const std::string& team) {
	return binding.team_candidates
		&& std::find(binding.team_candidates->begin(), binding.team_candidates->end(), team) != binding.team_candidates->end();
}
} // namespace

Binding select_team(const Binding& binding, const std::optional<std::string>& requested) {
	if (!requested || requested->empty()) return binding;
	if (binding.team_id == requested) return binding;
	if (!binding.team_id && candidate(binding, *requested)) {
		Binding selected = binding;
		selected.team_id = requested;
		return selected;
	}
	throw TeamSelectionError(binding_team_candidates(binding));
}

bool task_team_in_scope(const Binding& binding, const std::optional<std::string>& task_team) {
	if (task_team == binding.team_id) return true;
	if (binding.service()) return false;
	if (!task_team) return binding.team_id.has_value();
	return !binding.team_id && candidate(binding, *task_team);
}

bool task_owner_in_scope(const Binding& binding, const std::optional<std::string>& task_owner) {
	return binding.service() || task_owner == std::optional<std::string>(binding.owner_id);
}

std::optional<std::string> late_bound_team(const Binding& binding, const std::optional<std::string>& task_team) {
	return task_team ? std::nullopt : binding.team_id;
}

} // namespace concordia::actio
