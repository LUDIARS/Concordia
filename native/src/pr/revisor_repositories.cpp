// Domain: revisor-local-pr
#include "pr/revisor_repositories.hpp"

#include "projects/views.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stdexcept>

namespace concordia::pr {

using lapilli::Json;

namespace {

const std::string* text_field(const Json& row, const char* name) {
	const auto it = row.find(name);
	return it != row.end() && it->is_string() ? it->get_ptr<const Json::string_t*>() : nullptr;
}

bool all_strings(const Json& value) {
	return value.is_array() && std::all_of(value.begin(), value.end(), [](const Json& item) { return item.is_string(); });
}

bool is_true(const Json& row, const char* name) {
	const auto it = row.find(name);
	return it != row.end() && it->is_boolean() && it->get<bool>();
}

std::optional<RepositoryTestCase> parse_test_case(const Json& row) {
	if (!row.is_object()) return std::nullopt;
	const auto* name = text_field(row, "name");
	const auto* command = text_field(row, "command");
	const auto* cwd = text_field(row, "cwd");
	const auto args = row.find("args");
	const auto timeout = row.find("timeoutMs");
	const auto kinds = row.find("kinds");
	if (!name || !command || !cwd || args == row.end() || !all_strings(*args) || timeout == row.end() || !timeout->is_number()) return std::nullopt;
	const bool has_kinds = kinds != row.end() && !kinds->is_null();
	if (has_kinds && !all_strings(*kinds)) return std::nullopt;
	RepositoryTestCase out{*name, *command, args->get<std::vector<std::string>>(), *cwd, *timeout, std::nullopt, is_true(row, "runtime"), is_true(row, "always")};
	if (has_kinds) out.kinds = kinds->get<std::vector<std::string>>();
	return out;
}

std::optional<RepositoryRecord> parse_record(const Json& row) {
	if (!row.is_object()) return std::nullopt;
	const auto* repository = text_field(row, "repository");
	const auto* root_path = text_field(row, "rootPath");
	const auto* base_ref = text_field(row, "baseRef");
	const auto cases = row.find("testCases");
	if (!repository || !root_path || !base_ref || cases == row.end() || !cases->is_array()) return std::nullopt;
	RepositoryRecord out{*repository, *root_path, *base_ref, std::nullopt, {}};
	if (row.contains("workflow")) {
		const auto* workflow = text_field(row, "workflow");
		if (!workflow || (*workflow != "revisor" && *workflow != "github")) return std::nullopt;
		out.workflow = *workflow;
	}
	for (const auto& item : *cases) {
		auto parsed = parse_test_case(item);
		if (!parsed) return std::nullopt;
		out.test_cases.push_back(std::move(*parsed));
	}
	return out;
}

class RepositoryClient {
public:
	explicit RepositoryClient(RepositoryClientOptions options) : options_(std::move(options)) {}

	std::vector<RepositoryRecord> list() const {
		const auto response = request("GET", std::nullopt, "");
		const auto body = lapilli::json::try_parse(response.body);
		if (!response.ok()) throw failure("Revisor repository listing failed", response.status, body);
		return parse_repository_records(body ? *body : Json());
	}

	void save(const Json& body, const std::string& subject) const {
		const auto token = options_.token ? lapilli::text::js_trim(options_.token()) : std::string();
		if (token.empty()) throw std::runtime_error("Revisor workflow token is required (workflow token unset)");
		const auto response = request("POST", body.dump(), token);
		if (!response.ok()) throw failure("Revisor repository " + subject + " update failed", response.status, lapilli::json::try_parse(response.body));
	}

private:
	static std::runtime_error failure(const std::string& what, int status, const std::optional<Json>& body) {
		const auto* detail = body && body->is_object() ? text_field(*body, "error") : nullptr;
		return std::runtime_error(what + " (" + std::to_string(status) + ")" + (detail ? ": " + *detail : ""));
	}

	lapilli::http::ClientResponse request(const std::string& method, const std::optional<std::string>& body, const std::string& token) const {
		const auto started = options_.now();
		const int port = options_.resolve_port();
		const auto remaining = options_.timeout_ms - (options_.now() - started);
		if (remaining <= 0) throw std::runtime_error("Revisor repository request timed out resolving \"revisor\"");
		lapilli::http::ClientRequest request;
		request.method = method;
		request.url = "http://127.0.0.1:" + std::to_string(port) + "/v1/repositories";
		//転送先へ token を渡さない
		request.redirect = lapilli::http::RedirectMode::error;
		request.timeout = std::chrono::milliseconds(remaining);
		request.connect_timeout = request.timeout;
		request.user_agent = "concordia";
		lapilli::http::set_header(request.headers, "x-concordia-actor", "concordia");
		if (body) {
			lapilli::http::set_header(request.headers, "authorization", "Bearer " + token);
			lapilli::http::set_header(request.headers, "content-type", "application/json");
			request.body = *body;
		}
		return options_.fetch ? options_.fetch(request) : lapilli::http::fetch(request);
	}

	RepositoryClientOptions options_;
};

} // namespace

Json RepositoryTestCase::json() const {
	return Json{{"name", name}, {"command", command}, {"args", args}, {"cwd", cwd}, {"timeout_ms", timeout_ms}, {"kinds", kinds ? Json(*kinds) : Json(nullptr)},
		{"runtime", runtime}, {"always", always}};
}

std::vector<RepositoryRecord> parse_repository_records(const Json& body) {
	if (!body.is_object() || !body.contains("repositories") || !body.at("repositories").is_array()) {
		throw std::runtime_error("Revisor returned an invalid repository listing");
	}
	std::vector<RepositoryRecord> out;
	for (const auto& row : body.at("repositories")) {
		auto record = parse_record(row);
		if (!record) throw std::runtime_error("Revisor returned an invalid repository record");
		out.push_back(std::move(*record));
	}
	return out;
}

Json registration_body(const RepositoryRecord& record, const std::vector<RepositoryTestCase>& test_cases, const std::optional<std::string>& workflow) {
	Json cases = Json::array();
	for (const auto& test_case : test_cases) cases.push_back(test_case.json());
	Json out{{"repository", record.repository}, {"root_path", record.root_path}, {"base_ref", record.base_ref}, {"test_cases", std::move(cases)}};
	if (workflow) out["workflow"] = *workflow;
	return out;
}

const RepositoryRecord* find_repository_record(const std::vector<RepositoryRecord>& records, const projects::ProjectCodeRow& row) {
	if (const auto name = row.repo_origin ? projects::owner_repo_from_origin(*row.repo_origin) : std::nullopt) {
		for (const auto& record : records) {
			if (lapilli::text::ascii_iequals(record.repository, *name)) return &record;
		}
	}
	const auto path = projects::normalize_repo_path(row.repo_path);
	for (const auto& record : records) {
		if (projects::normalize_repo_path(record.root_path) == path) return &record;
	}
	return nullptr;
}

RepositoryAdmin repository_client(RepositoryClientOptions options) {
	const auto client = std::make_shared<const RepositoryClient>(std::move(options));
	RepositoryAdmin admin;
	admin.list = [client] { return client->list(); };
	admin.set_workflow = [client](const RepositoryRecord& record, const std::string& workflow) {
		client->save(registration_body(record, record.test_cases, workflow), "workflow");
	};
	admin.set_test_cases = [client](const RepositoryRecord& record, const std::vector<RepositoryTestCase>& cases) {
		client->save(registration_body(record, cases), "test cases");
	};
	return admin;
}

struct RepositorySnapshot::State {
	std::mutex mutex;
	std::condition_variable changed;
	std::optional<std::vector<RepositoryRecord>> list;
	std::int64_t at = 0;
	bool in_flight = false;
	std::uint64_t generation = 0;	//invalidate の前に出た取得の結果を使わないための世代
};

RepositorySnapshot::RepositorySnapshot(Options options) : options_(std::move(options)), state_(std::make_shared<State>()) {}

void RepositorySnapshot::refresh_locked(const std::shared_ptr<State>& state) {
	if (state->in_flight) return;
	state->in_flight = true;
	const auto started = state->generation;
	const bool posted = options_.post([state, started, list = options_.list, now = options_.now] {
		std::optional<std::vector<RepositoryRecord>> loaded;
		try {
			loaded = list();
		} catch (const std::exception&) {
			//失敗は前の写しを残す (max_stale_ms を過ぎれば read が「分からない」を返す)
		}
		const std::lock_guard lock(state->mutex);
		if (state->generation != started) return;
		if (loaded) {
			state->list = std::move(loaded);
			state->at = now();
		}
		state->in_flight = false;
		state->changed.notify_all();
	});
	if (!posted) state->in_flight = false;
}

std::optional<std::vector<RepositoryRecord>> RepositorySnapshot::read() {
	const auto state = state_;
	std::unique_lock lock(state->mutex);
	if (!state->list) {
		refresh_locked(state);
		state->changed.wait_for(lock, std::chrono::milliseconds(options_.cold_wait_ms), [&state] { return !state->in_flight; });
	} else if (options_.now() - state->at > options_.fresh_ms) {
		refresh_locked(state);
	}
	if (!state->list || options_.now() - state->at > options_.max_stale_ms) return std::nullopt;
	return state->list;
}

void RepositorySnapshot::invalidate() {
	const std::lock_guard lock(state_->mutex);
	++state_->generation;
	state_->list.reset();
	state_->in_flight = false;
	state_->changed.notify_all();
}

} // namespace concordia::pr
