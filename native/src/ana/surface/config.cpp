// Domain: ana-engine
#include "ana/surface/config.hpp"

#include "cron/policy.hpp"

#include <lapilli/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace concordia::ana::surface {

namespace {

namespace fs = std::filesystem;

constexpr std::size_t kMaxFileBytes = 1024 * 1024;
constexpr std::size_t kMaxList = 256;

Checked<std::string> read_file(const fs::path& path, const std::string& at) {
	std::ifstream file(path, std::ios::binary);
	if (!file) return std::unexpected(ContractError{at, "ファイルを開けない: " + path.string()});
	std::string text(std::istreambuf_iterator<char>(file), {});
	if (text.size() > kMaxFileBytes) return std::unexpected(ContractError{at, "ファイルが大きすぎる: " + path.string()});
	return text;
}
Checked<Json> read_json(const fs::path& path, const std::string& at) {
	auto text = read_file(path, at);
	if (!text) return std::unexpected(text.error());
	std::string why;
	auto value = lapilli::json::try_parse(*text, {}, &why);
	if (!value) return std::unexpected(ContractError{at, "JSON として読めない: " + why});
	return std::move(*value);
}

bool is_project(std::string_view text) { return text == "*" || is_id(text); }

//文字列の一覧。同じ値を 2 度書いたら拒む
std::set<std::string> read_set(ObjectReader& r, std::string_view key, bool (*valid)(std::string_view), const char* expected) {
	std::set<std::string> out;
	const Json* list = r.array(key, 1, kMaxList);
	if (list == nullptr) return out;
	for (const auto& item : *list) {
		if (!item.is_string() || !valid(item.get_ref<const std::string&>())) {
			r.fail(key, std::string(expected) + " だけを並べる");
			break;
		}
		if (!out.insert(item.get<std::string>()).second) r.fail(key, "同じ値が 2 つある");
	}
	return out;
}

//一覧の 1 件ずつを読む。失敗したら、その理由を親に残して止める
void each(ObjectReader& r, std::string_view key, const std::function<std::optional<ContractError>(const Json& item, const std::string& path)>& read) {
	if (r.optional_member(key) == nullptr) return;
	const Json* list = r.array(key, 0, kMaxList);
	if (list == nullptr) return;
	for (std::size_t i = 0; i < list->size() && r.ok(); ++i) {
		if (const auto error = read((*list)[i], index_path(r.at(key), i))) r.adopt(*error);
	}
}

//https か ssh の URL で、資格が入っていないこと。値は理由に載せない
std::optional<std::string> url_problem(std::string_view url) {
	constexpr std::string_view https = "https://";
	constexpr std::string_view ssh = "ssh://";
	if (url.starts_with("git@") && url.contains(':')) return std::nullopt;
	if (!url.starts_with(https) && !url.starts_with(ssh)) return "https か ssh の URL が要る";
	const bool secure = url.starts_with(https);
	const auto rest = url.substr(secure ? https.size() : ssh.size());
	const auto authority = rest.substr(0, rest.find('/'));
	const auto at = authority.rfind('@');
	//ssh の利用者名だけは資格ではない
	if (at != std::string_view::npos && (secure || authority.substr(0, at).contains(':'))) return "URL に資格を書かない (git の資格の仕組みを使う)";
	return std::nullopt;
}

bool is_env_name(std::string_view text) {
	return !text.empty() && text.size() <= 96 && text.front() >= 'A' && text.front() <= 'Z' &&
		std::ranges::all_of(text, [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; });
}

std::optional<ContractError> read_role(const Json& value, const std::string& path, Config& out) {
	ObjectReader r(value, path, {"person", "roles", "projects"});
	RoleGrant grant;
	grant.person = r.id("person");
	grant.roles = read_set(r, "roles", is_name, "Name");
	grant.projects = read_set(r, "projects", is_project, "プロジェクトか \"*\"");
	out.roles.push_back(std::move(grant));
	return r.error();
}

std::optional<ContractError> read_target(const Json& value, const std::string& path, Config& out) {
	ObjectReader r(value, path, {"project", "targetId", "repoId", "repo", "remoteId", "remoteRef", "url"});
	PublishTarget target;
	target.project = r.id("project");
	target.remote.target = {r.id("targetId"), r.id("repoId"), r.text("repo"), r.id("remoteId"), r.text("remoteRef")};
	target.remote.url = r.text("url");
	if (!r.ok()) return r.error();
	const auto& [target_id, repo_id, repo, remote_id, ref] = target.remote.target;
	if (std::ranges::count(repo, '/') != 1 || repo.starts_with('/') || repo.ends_with('/')) r.fail("repo", "owner/name の形でない");
	if (!ref.starts_with("refs/heads/") || ref.size() == 11) r.fail("remoteRef", "完全な ref (refs/heads/…) が要る");
	if (const auto problem = url_problem(target.remote.url)) r.fail("url", *problem);
	if (out.target(target.project, target_id) != nullptr) r.fail("targetId", "同じプロジェクトに同じ targetId がある");
	out.targets.push_back(std::move(target));
	return r.error();
}

std::optional<ContractError> read_peer(const Json& value, const std::string& path, WireConfig& out) {
	ObjectReader r(value, path, {"service", "host", "port", "keys", "subjects", "projects", "durableLedger"});
	WirePeer peer;
	peer.service = r.id("service");
	if (peer.service == "revisor" || peer.service == "nexus" || peer.service == "session-runs" || peer.service == kTaskService) r.fail("service", "内蔵の提供者と同じ名前");
	if (std::ranges::contains(out.peers, peer.service, &WirePeer::service)) r.fail("service", "同じサービスが 2 つある");
	peer.host = r.text("host");
	peer.port = static_cast<std::uint16_t>(r.integer("port", 1, 65535));
	peer.keys = read_set(r, "keys", is_hash, "公開鍵の指紋 (SHA-256 の小文字 hex)");
	peer.subjects = read_set(r, "subjects", is_subject, "Subject");
	peer.projects = read_set(r, "projects", is_project, "プロジェクトか \"*\"");
	peer.durable_ledger = r.boolean("durableLedger");
	for (const auto& known : out.peers) {
		if (std::ranges::any_of(peer.keys, [&known](const auto& key) { return known.keys.contains(key); })) r.fail("keys", "別のサービスと同じ鍵");
	}
	out.peers.push_back(std::move(peer));
	return r.error();
}

std::optional<ContractError> read_wire(const Json& value, const fs::path& base, const SecretReader& take_secret, WireConfig& out) {
	ObjectReader r(value, "config.wire", {"maxFrameBytes", "identity", "listen", "peers"});
	out.registry = wire::assigned_registry(static_cast<std::uint32_t>(r.integer("maxFrameBytes", wire::kMinMaxFrameBytes, wire::kMaxMaxFrameBytes)));
	if (const Json* identity = r.member("identity")) {
		ObjectReader i(*identity, r.at("identity"), {"certificateFile", "privateKeyEnv"});
		const auto file = i.text("certificateFile");
		const auto name = i.text("privateKeyEnv");
		if (i.ok() && !is_env_name(name)) i.fail("privateKeyEnv", "環境変数の名前を書く (鍵の値は書かない)");
		if (i.ok()) {
			auto certificate = read_file(base / file, i.at("certificateFile"));
			auto key = take_secret(name);
			if (!certificate) i.adopt(certificate.error());
			else if (!key) i.fail("privateKeyEnv", "環境変数が無い: " + name);
			else out.identity = {std::move(*certificate), std::move(*key)};
		}
		if (!i.ok()) r.adopt(*i.error());
	}
	if (const Json* listen = r.optional_member("listen")) {
		ObjectReader l(*listen, r.at("listen"), {"address", "port"});
		out.listen = WireListen{l.text("address"), static_cast<std::uint16_t>(l.integer("port", 1, 65535))};
		if (!l.ok()) r.adopt(*l.error());
	}
	each(r, "peers", [&out](const Json& item, const std::string& path) { return read_peer(item, path, out); });
	return r.error();
}

std::optional<ContractError> read_providers(const Json& value, Config& out) {
	ObjectReader r(value, "config.providers", {"revisor", "nexus", "sessionRuns", "agentTasks"});
	const auto one = [&r](std::string_view key, std::set<std::string>& projects) {
		const Json* provider = r.optional_member(key);
		if (provider == nullptr) return;
		ObjectReader p(*provider, r.at(key), {"projects"});
		projects = read_set(p, "projects", is_project, "プロジェクトか \"*\"");
		if (!p.ok()) r.adopt(*p.error());
	};
	one("revisor", out.revisor_projects);
	one("nexus", out.nexus_projects);
	if (const Json* jobs = r.optional_member("sessionRuns")) {
		ObjectReader p(*jobs, r.at("sessionRuns"), {"projects", "unattended", "owner"});
		out.job_projects = read_set(p, "projects", is_project, "プロジェクトか \"*\"");
		if (p.has("unattended")) out.unattended_jobs = p.boolean("unattended");
		out.job_owner = p.optional_id("owner").value_or("");
		//確認なしで動かす範囲は、プロジェクトの名前で 1 つずつ書かせる
		if (out.unattended_jobs && out.job_projects.contains("*")) p.fail("projects", "unattended を入れるときは、プロジェクトを名前で書く");
		if (out.unattended_jobs && out.job_projects.empty()) p.fail("projects", "unattended を入れるときは、プロジェクトを 1 つ以上書く");
		if (!p.ok()) r.adopt(*p.error());
	}
	if (const Json* tasks = r.optional_member("agentTasks")) {
		ObjectReader p(*tasks, r.at("agentTasks"), {"projects", "agents", "maxPerDay", "unattended", "owner"});
		//頼む文は外へ出るので、プロジェクトも相手も名前で 1 つずつ書かせる
		out.task_projects = read_set(p, "projects", is_id, "プロジェクト");
		out.task_rules.agents = read_set(p, "agents", cron::is_agent, "dots・duet・muse・grok・gemini");
		out.task_rules.max_per_day = p.integer("maxPerDay", 1, 100);
		if (p.has("unattended")) out.unattended_tasks = p.boolean("unattended");
		out.task_owner = p.optional_id("owner").value_or("");
		//確認なしで頼む範囲は、プロジェクトも相手も空にしない (空のまま開いたつもりにさせない)
		if (out.unattended_tasks && out.task_projects.empty()) p.fail("projects", "unattended を入れるときは、プロジェクトを 1 つ以上書く");
		if (out.unattended_tasks && out.task_rules.agents.empty()) p.fail("agents", "unattended を入れるときは、相手を 1 つ以上書く");
		if (!p.ok()) r.adopt(*p.error());
	}
	return r.error();
}

std::optional<ContractError> read_gate(const Json& value, const std::string& path, const fs::path& base, Config& out) {
	ObjectReader r(value, path, {"project", "policy", "sheet"});
	workflows::GateRule rule;
	rule.project = r.id("project");
	const auto policy = r.text("policy");
	const auto sheet = r.text("sheet");
	if (r.ok() && !out.workflow_projects.contains(rule.project)) r.fail("project", "workflows.projects に無いプロジェクト");
	if (!r.ok()) return r.error();
	auto read = read_json(base / policy, r.at("policy"));
	if (!read) return read.error();
	rule.policy = std::move(*read);
	const auto kept = read_json(base / sheet, r.at("sheet"));
	if (!kept) return kept.error();
	ObjectReader s(*kept, r.at("sheet"), {"group", "title", "definition"});
	if (const Json* definition = s.member("definition")) rule.definition = *definition;
	if (!s.ok()) return s.error();
	if (const auto problem = workflows::gate_problem(rule, r.at("policy"))) return problem;
	const auto same = [&rule](const workflows::GateRule& known) {
		return known.project == rule.project && known.policy.at("issuer") == rule.policy.at("issuer") && known.policy.at("artifact") == rule.policy.at("artifact");
	};
	if (std::ranges::any_of(out.gates, same)) return ContractError{r.at("policy"), "同じプロジェクトの同じ成果物に、決まりが 2 つある"};
	out.gates.push_back(std::move(rule));
	return std::nullopt;
}

std::optional<ContractError> read_document(const fs::path& path, const SecretReader& take_secret, Config& out) {
	const auto document = read_json(path, "CONCORDIA_ANA_CONFIG");
	if (!document) return document.error();
	const auto base = path.parent_path();
	ObjectReader r(*document, "config", {"publicHost", "roles", "providers", "targets", "flows", "workflows", "wire"});
	if (r.has("publicHost")) out.public_host = r.boolean("publicHost");
	each(r, "roles", [&out](const Json& item, const std::string& at) { return read_role(item, at, out); });
	each(r, "targets", [&out](const Json& item, const std::string& at) { return read_target(item, at, out); });
	each(r, "flows", [&out, &base](const Json& item, const std::string& at) -> std::optional<ContractError> {
		if (!item.is_string() || !is_text(item.get_ref<const std::string&>())) return ContractError{at, "ファイルの道が要る"};
		const auto text = read_json(base / item.get<std::string>(), at);
		if (!text) return text.error();
		auto flow = parse_flow(*text);
		if (!flow) return ContractError{at, flow.error().text()};
		if (std::ranges::contains(out.flows, flow->flow, &FlowDefinition::flow)) return ContractError{at, "同じ名前のフローが 2 つある: " + flow->flow};
		out.flows.push_back(std::move(*flow));
		return std::nullopt;
	});
	if (const Json* providers = r.optional_member("providers")) {
		if (const auto error = read_providers(*providers, out)) r.adopt(*error);
	}
	if (const Json* workflows = r.optional_member("workflows")) {
		ObjectReader w(*workflows, r.at("workflows"), {"projects", "schedules", "gates"});
		out.workflow_projects = read_set(w, "projects", is_id, "プロジェクト");
		if (w.has("schedules")) out.workflow_schedules = w.boolean("schedules");
		//周期は、登録を開いたプロジェクトがあって初めて意味を持つ。空のまま開かせない
		if (out.workflow_schedules && out.workflow_projects.empty()) w.fail("projects", "schedules を入れるときは、プロジェクトを 1 つ以上書く");
		each(w, "gates", [&out, &base](const Json& item, const std::string& at) { return read_gate(item, at, base, out); });
		if (!w.ok()) r.adopt(*w.error());
	}
	if (const Json* wire = r.optional_member("wire"); wire != nullptr && r.ok()) {
		if (const auto error = read_wire(*wire, base, take_secret, out.wire.emplace())) r.adopt(*error);
	}
	return r.error();
}

//まだ無いファイルでも、道をたどった先が同じなら同じファイルとみなす
bool same_file(const fs::path& a, const fs::path& b) {
	std::error_code ignored;
	if (fs::equivalent(a, b, ignored)) return true;
	const auto left = fs::weakly_canonical(fs::absolute(a, ignored), ignored);
	const auto right = fs::weakly_canonical(fs::absolute(b, ignored), ignored);
	return left == right;
}

} // namespace

bool Config::has_role(const std::string& person, const std::string& role, const std::string& project) const {
	return std::ranges::any_of(roles, [&](const RoleGrant& grant) {
		return grant.person == person && grant.roles.contains(role) && (grant.projects.contains(project) || grant.projects.contains("*"));
	});
}

bool Config::has_any_role(const std::string& person, const std::string& project) const {
	return std::ranges::any_of(roles, [&](const RoleGrant& grant) {
		return grant.person == person && !grant.roles.empty() && (grant.projects.contains(project) || grant.projects.contains("*"));
	});
}

const PublishTarget* Config::target(const std::string& project, const std::string& target_id) const {
	const auto found = std::ranges::find_if(targets, [&](const PublishTarget& t) { return t.project == project && t.remote.target.target_id == target_id; });
	return found == targets.end() ? nullptr : &*found;
}

Checked<std::optional<Config>> read_config(const concordia::config::Env& env, const SecretReader& take_secret) {
	const auto fail = [](const char* name, std::string message) { return std::unexpected(ContractError{name, std::move(message)}); };
	const auto flag = env.get("CONCORDIA_ANA").value_or("0");
	if (flag != "1" && flag != "0") return fail("CONCORDIA_ANA", "1 か 0 だけ");
	if (flag == "0") return std::nullopt;

	Config out;
	out.tenant = env.get("CONCORDIA_ANA_TENANT").value_or("");
	if (!is_id(out.tenant)) return fail("CONCORDIA_ANA_TENANT", "必須。Id の形 (英数字と . _ - で 96 文字まで)");
	out.db_path = env.get("CONCORDIA_ANA_DB_PATH").value_or("");
	if (out.db_path.empty()) return fail("CONCORDIA_ANA_DB_PATH", "必須");
	if (const auto main_db = env.get("CONCORDIA_DB_PATH"); main_db && same_file(*main_db, out.db_path)) {
		return fail("CONCORDIA_ANA_DB_PATH", "CONCORDIA_DB_PATH と同じファイルは使えない。運営の台帳は別のファイルに置く");
	}
	out.db_create = env.get("CONCORDIA_DB_CREATE") == std::optional<std::string>("1");
	if (const auto path = env.get("CONCORDIA_ANA_CONFIG")) {
		if (auto error = read_document(*path, take_secret, out)) return std::unexpected(std::move(*error));
	}
	return out;
}

} // namespace concordia::ana::surface
