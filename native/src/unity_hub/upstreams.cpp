#include "unity_hub/upstreams.hpp"

#include "actio/task_pages.hpp"
#include "excubitor/service_port.hpp"
#include "org/store.hpp"
#include "shared/text.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace concordia::unity_hub {

namespace {

using lapilli::url::encode_uri_component;
using org::text_of;

constexpr std::size_t kServiceBodyMax = 8u << 20;
constexpr const char* kNotionApi = "https://api.notion.com/v1/";
constexpr const char* kNotionVersion = "2025-09-03";
constexpr int kNotionPageSize = 50;
constexpr std::chrono::seconds kNotionTimeout{15};
constexpr std::chrono::seconds kGhTimeout{30};
constexpr std::chrono::seconds kGhDiffTimeout{60};
constexpr long long kDiffMaxChars = 400000;

[[noreturn]] void upstream(const std::string& message) { throw HubError(ErrorCode::upstream_unavailable, message); }

const Json* at(const Json* value, const char* key) {
	if (!value || !value->is_object()) return nullptr;
	const auto it = value->find(key);
	return it == value->end() ? nullptr : &*it;
}

const Json* object_at(const Json* value, const char* key) {
	const auto* found = at(value, key);
	return found && found->is_object() ? found : nullptr;
}

std::string without_trailing_slashes(std::string text) {
	while (!text.empty() && text.back() == '/') text.pop_back();
	return text;
}

std::optional<Reconstruction> reconstruction_of(const Json* proposal) {
	const auto id = proposal ? text_of(*proposal, "id") : std::nullopt;
	if (!id) return std::nullopt;
	const auto* changes = at(object_at(proposal, "plan"), "changes");
	return Reconstruction{*id, changes && changes->is_array() ? changes->size() : 0};
}

std::string project_path(const std::string& project_id, const std::string& rest) { return "/api/projects/" + encode_uri_component(project_id) + rest; }

//---- Notion

std::string plain_text(const Json* items) {
	std::string out;
	if (!items || !items->is_array()) return out;
	for (const auto& item : *items) {
		if (item.is_object()) out += text_of(item, "plain_text").value_or("");
	}
	return out;
}

std::optional<Json> board_item(const Json& page, const NotionBoard& board) {
	const auto page_id = page.is_object() ? text_of(page, "id") : std::nullopt;
	if (!page_id) return std::nullopt;
	const auto* properties = object_at(&page, "properties");
	const auto property = [&](const std::string& name) { return object_at(properties, name.c_str()); };
	const auto* status = object_at(property(board.status_property), board.status_type.c_str());
	Json assignees = Json::array();
	if (board.assignees_property) {
		if (const auto* people = at(property(*board.assignees_property), "people"); people && people->is_array()) {
			for (const auto& person : *people) {
				const auto name = person.is_object() ? text_of(person, "name") : std::nullopt;
				if (name && !name->empty()) assignees.push_back(*name);
			}
		}
	}
	const auto* date = board.due_property ? object_at(property(*board.due_property), "date") : nullptr;
	return Json{{"pageId", *page_id}, {"title", plain_text(at(property(board.title_property), "title"))},
		{"status", org::or_null(status ? text_of(*status, "name") : std::nullopt)}, {"assignees", assignees},
		{"due", org::or_null(date ? text_of(*date, "start") : std::nullopt)}, {"url", org::or_null(text_of(page, "url"))}};
}

//渡された項目だけを組む
Json board_properties(const NotionBoard& board, const Json& input) {
	Json out = Json::object();
	if (const auto title = text_of(input, "title")) {
		out[board.title_property] = Json{{"title", Json::array({Json{{"type", "text"}, {"text", Json{{"content", *title}}}}})}};
	}
	if (const auto status = text_of(input, "status")) out[board.status_property] = Json{{board.status_type, Json{{"name", *status}}}};
	if (const auto due = input.find("due"); due != input.end()) {
		if (!board.due_property) throw HubError(ErrorCode::invalid_request, "this board has no due property");
		out[*board.due_property] = Json{{"date", due->is_null() ? Json(nullptr) : Json{{"start", *due}}}};
	}
	return out;
}

std::string notion_id(std::string text) {
	std::erase(text, '-');
	return lapilli::text::ascii_lower(text);
}

std::string credential_env(const std::string& key) {
	auto out = lapilli::text::ascii_upper(key);
	for (auto& c : out) {
		if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) c = '_';
	}
	return "CC_NOTION_TOKEN_" + out;
}

//---- gh。本文は引数に書かず一時ファイルで渡す

class BodyFile {
public:
	explicit BodyFile(const std::string& body) : dir_(std::filesystem::temp_directory_path() / ("cc-glab-unity-" + shared::random_uuid())) {
		std::filesystem::create_directory(dir_);
		std::filesystem::permissions(dir_, std::filesystem::perms::owner_all);
		std::ofstream out(dir_ / "body.md", std::ios::binary);
		out << body;
		if (!out.flush()) upstream("cannot write a temporary file");
	}
	~BodyFile() {
		std::error_code ignored;
		std::filesystem::remove(dir_ / "body.md", ignored);
		std::filesystem::remove(dir_, ignored);
	}
	BodyFile(const BodyFile&) = delete;
	BodyFile& operator=(const BodyFile&) = delete;
	[[nodiscard]] std::string path() const {
		const auto utf8 = (dir_ / "body.md").u8string();
		return {utf8.begin(), utf8.end()};
	}

private:
	std::filesystem::path dir_;
};

void require_repo(const std::string& repo) {
	if (!is_repo_name(repo)) throw HubError(ErrorCode::invalid_request, "repo must be owner/name");
}

//---- Actio

//先頭が YYYY-MM-DD ならその 10 文字
std::optional<std::string> calendar_date(const Json& row, const char* column) {
	const auto text = text_of(row, column);
	if (!text || text->size() < 10) return std::nullopt;
	for (std::size_t i = 0; i < 10; ++i) {
		const char c = (*text)[i];
		if (i == 4 || i == 7 ? c != '-' : c < '0' || c > '9') return std::nullopt;
	}
	return text->substr(0, 10);
}

ActiveSprint::Progress progress_of(const Json& row) {
	ActiveSprint::Progress out;
	if (const auto* total = at(&row, "total"); total && total->is_number()) out.total = total->get<double>();
	//1 つでも数でなければ全部を無いものにする
	if (const auto* counts = object_at(&row, "byStatus");
		counts && std::all_of(counts->begin(), counts->end(), [](const Json& n) { return n.is_number(); })) {
		for (const auto& [status, count] : counts->items()) out.by_status[status] = count.get<double>();
	}
	return out;
}

//形が違えば進行中のスプリントは無いものにする
std::optional<ActiveSprint> sprint_of(const Json* row) {
	const auto* tasks = object_at(row, "tasks");
	if (!tasks) return std::nullopt;
	const auto id = text_of(*row, "id");
	const auto starts = calendar_date(*row, "startsOn");
	const auto ends = calendar_date(*row, "endsOn");
	if (!id || !starts || !ends) return std::nullopt;
	const auto* project = object_at(tasks, "project");
	return ActiveSprint{*id, text_of(*row, "name").value_or(""), text_of(*row, "goal"), *starts, *ends, progress_of(*tasks),
		project ? progress_of(*project) : ActiveSprint::Progress{}};
}

//assigneeId と deadline は無いか文字列か null
std::optional<Json> task_row(const Json& item) {
	if (!item.is_object()) return std::nullopt;
	const auto id = text_of(item, "id");
	if (!id || id->empty() || !text_of(item, "title") || !text_of(item, "status")) return std::nullopt;
	for (const char* column : {"assigneeId", "deadline"}) {
		if (const auto* value = at(&item, column); value && !value->is_null() && !value->is_string()) return std::nullopt;
	}
	return item;
}

template <class Work>
auto actio_call(Work&& work) {
	try {
		return work();
	} catch (const HubError&) {
		throw;
	} catch (const std::exception&) {
		upstream("Actio is unavailable");
	}
}

} // namespace

Json ServiceHttp::request(const std::string& service, const std::string& method, const std::string& path, const std::optional<Json>& body,
	std::chrono::milliseconds timeout) const {
	std::optional<int> port;
	try {
		port = excubitor::resolve_service_port(find_(service));
	} catch (const std::exception&) {
	}
	if (!port) upstream(service + " is not registered in the Excubitor catalog");
	const auto origin = "http://127.0.0.1:" + std::to_string(*port);
	lapilli::http::ClientRequest request;
	request.method = method;
	request.url = origin + path;
	request.redirect = lapilli::http::RedirectMode::error;
	request.timeout = timeout;
	request.max_body = kServiceBodyMax;
	request.headers = {{"accept", "application/json"}};
	if (body) {
		request.body = lapilli::json::stringify(*body);
		//Praeforma は書き込みに Origin を求める
		request.headers.emplace_back("content-type", "application/json");
		request.headers.emplace_back("origin", origin);
	}
	lapilli::http::ClientResponse response;
	try {
		response = fetch_(request);
	} catch (const std::exception&) {
		upstream(service + " is unreachable");
	}
	if (response.status == 404) throw HubError(ErrorCode::not_found, service + ": not found");
	if (!response.ok()) upstream(service + " returned HTTP " + std::to_string(response.status));
	auto parsed = lapilli::json::try_parse(response.body);
	if (!parsed) upstream(service + " returned an unreadable response");
	return std::move(*parsed);
}

std::string Praeforma::create_fragment(const std::string& project_id, const std::string& content, const std::string& source_event_id) const {
	const auto response = http_.post("praeforma", project_path(project_id, "/spec-fragments"), Json{{"content", content}, {"sourceEventId", source_event_id}});
	const auto* fragment = object_at(&response, "fragment");
	const auto id = fragment ? text_of(*fragment, "id") : std::nullopt;
	if (!id || text_of(*fragment, "sourceEventId") != source_event_id) upstream("Praeforma did not confirm the fragment");
	return *id;
}

std::optional<Reconstruction> Praeforma::request_reconstruction(const std::string& project_id) const {
	try {
		const auto response =
			http_.post("praeforma", project_path(project_id, "/spec-versions/reconstructions"), Json::object(), std::chrono::minutes(5));
		return reconstruction_of(object_at(&response, "proposal"));
	} catch (const HubError&) {
		//ほかの再構築が動いているなど Praeforma の側の都合。断片は残す
		return std::nullopt;
	}
}

std::map<std::string, std::string> Praeforma::fragment_states(const std::string& project_id) const {
	const auto response = http_.get("praeforma", project_path(project_id, "/spec-fragments?limit=100&offset=0"));
	std::map<std::string, std::string> out;
	if (const auto* items = at(&response, "items"); items && items->is_array()) {
		for (const auto& item : *items) {
			const auto* disposition = object_at(&item, "disposition");
			const auto id = item.is_object() ? text_of(item, "id") : std::nullopt;
			const auto state = disposition ? text_of(*disposition, "state") : std::nullopt;
			if (id && state) out[*id] = *state;
		}
	}
	return out;
}

std::optional<Reconstruction> Praeforma::pending_reconstruction(const std::string& project_id) const {
	const auto response = http_.get("praeforma", project_path(project_id, "/spec-versions/reconstructions"));
	if (const auto* proposal = object_at(&response, "proposal")) return reconstruction_of(proposal);
	const auto* items = at(&response, "items");
	return items && items->is_array() && !items->empty() && items->front().is_object() ? reconstruction_of(&items->front()) : std::nullopt;
}

void Praeforma::decide(const std::string& project_id, const std::string& reconstruction_id, const Json& decision) const {
	http_.post("praeforma", project_path(project_id, "/spec-versions/reconstructions/" + encode_uri_component(reconstruction_id) + "/decide"), decision);
}

std::optional<std::string> Praeforma::link_for(const std::string& project_id) const {
	if (!web_url_) return std::nullopt;
	return without_trailing_slashes(*web_url_) + "/projects/" + encode_uri_component(project_id) + "/specs";
}

const NotionBoard& NotionBoards::board_of(const Json& payload) const {
	const auto id = payload.at("boardId").get<std::string>();
	const auto it = std::find_if(boards_.begin(), boards_.end(), [&](const NotionBoard& board) { return board.id == id; });
	if (it == boards_.end()) throw HubError(ErrorCode::not_found, "board is not in glabUnityHub.notionBoards");
	return *it;
}

Json NotionBoards::call(const NotionBoard& board, const std::string& method, const std::string& path, const std::optional<Json>& body) const {
	const auto token = lapilli::text::js_trim(env_(credential_env(board.credential_key)).value_or(""));
	if (token.empty()) upstream("Notion credential for this board is not configured");
	lapilli::http::ClientRequest request;
	request.method = method;
	request.url = kNotionApi + path;
	request.redirect = lapilli::http::RedirectMode::error;
	request.timeout = kNotionTimeout;
	request.headers = {{"authorization", "Bearer " + token}, {"content-type", "application/json"}, {"notion-version", kNotionVersion}};
	if (body) request.body = lapilli::json::stringify(*body);
	lapilli::http::ClientResponse response;
	try {
		response = fetch_(request);
	} catch (const std::exception&) {
		upstream("Notion is unreachable");
	}
	switch (response.status) {
	case 404: throw HubError(ErrorCode::not_found, "Notion object not found");
	case 400: throw HubError(ErrorCode::invalid_request, "Notion rejected the update (check status / property names)");
	case 429: throw HubError(ErrorCode::rate_limited, "Notion rate limit");
	default: break;
	}
	if (!response.ok()) upstream("Notion returned HTTP " + std::to_string(response.status));
	return lapilli::json::parse(response.body);
}

Json NotionBoards::query(const Json& payload) const {
	const auto& board = board_of(payload);
	Json body{{"page_size", kNotionPageSize}};
	if (const auto cursor = text_of(payload, "cursor")) body["start_cursor"] = *cursor;
	const auto page = call(board, "POST", "data_sources/" + encode_uri_component(board.data_source_id) + "/query", body);
	Json items = Json::array();
	if (const auto* results = at(&page, "results"); results && results->is_array()) {
		for (const auto& row : *results) {
			if (auto item = board_item(row, board)) items.push_back(std::move(*item));
		}
	}
	return Json{{"items", std::move(items)}, {"nextCursor", org::or_null(text_of(page, "next_cursor"))}};
}

Json NotionBoards::update(const Json& payload) const {
	const auto& board = board_of(payload);
	if (!payload.contains("title") && !payload.contains("status") && !payload.contains("due")) throw HubError(ErrorCode::invalid_request, "nothing to update");
	const auto page_id = payload.at("pageId").get<std::string>();
	const auto path = "pages/" + encode_uri_component(page_id);
	const auto page = call(board, "GET", path, std::nullopt);
	const auto* parent = object_at(&page, "parent");
	const auto source = parent ? text_of(*parent, "data_source_id") : std::nullopt;
	//ほかのボードの行は書き換えない
	if (!source || notion_id(*source) != notion_id(board.data_source_id)) throw HubError(ErrorCode::not_found, "page is not on this board");
	call(board, "PATCH", path, Json{{"properties", board_properties(board, payload)}});
	return Json{{"pageId", page_id}};
}

Json NotionBoards::create(const Json& payload) const {
	const auto& board = board_of(payload);
	const auto created = call(board, "POST", "pages",
		Json{{"parent", Json{{"type", "data_source_id"}, {"data_source_id", board.data_source_id}}}, {"properties", board_properties(board, payload)}});
	const auto id = created.is_object() ? text_of(created, "id") : std::nullopt;
	if (!id) upstream("Notion did not return a page id");
	return Json{{"pageId", *id}};
}

std::string GithubIssues::create_issue(const std::string& repo, const std::string& title, const std::string& body, const std::vector<std::string>& labels) const {
	require_repo(repo);
	const BodyFile file(body);
	const std::vector<std::string> plain = {"issue", "create", "--repo", repo, "--title", title, "--body-file", file.path()};
	auto labelled = plain;
	for (const auto& label : labels) labelled.insert(labelled.end(), {"--label", label});
	const auto run = [&](const std::vector<std::string>& args) { return run_(args, kGhTimeout, pr::kGhDefaultMaxBuffer); };
	std::string printed;
	try {
		try {
			printed = run(labelled);
		} catch (const pr::GhError&) {
			if (labels.empty()) throw;
			printed = run(plain);
		}
	} catch (const pr::GhError&) {
		upstream("GitHub issue creation failed");
	}
	std::istringstream words(printed);
	for (std::string word; words >> word;) {
		if (word.starts_with("https://github.com/")) return word;
	}
	upstream("gh did not return the issue URL");
}

void GithubIssues::comment_on_pull_request(const std::string& repo, std::int64_t number, const std::string& body) const {
	require_repo(repo);
	const BodyFile file(body);
	run_({"pr", "comment", std::to_string(number), "--repo", repo, "--body-file", file.path()}, kGhTimeout, pr::kGhDefaultMaxBuffer);
}

std::string GithubIssues::pull_request_diff(const std::string& repo, std::int64_t number) const {
	require_repo(repo);
	const auto diff = run_({"pr", "diff", std::to_string(number), "--repo", repo}, kGhDiffTimeout, pr::kGhDefaultMaxBuffer);
	return lapilli::text::js_slice(diff, 0, kDiffMaxChars);
}

actio::Binding ActioSprints::binding(const std::string& project) const {
	auto found = binding_of_(project);
	if (!found) upstream("no Actio binding for this project (CONCORDIA_ACTIO_TASK_BINDINGS)");
	return std::move(*found);
}

SprintState ActioSprints::current(const std::string& project) const {
	const auto access = binding(project);
	const auto raw = actio_call([&] { return request_(access, "GET", "/api/projects/cc/" + encode_uri_component(access.project) + "/sprints", std::nullopt); });
	const auto generated = raw.is_object() ? text_of(raw, "generatedAt") : std::nullopt;
	if (!generated) upstream("Actio returned an unexpected sprint aggregate");
	SprintState out{*generated, std::nullopt};
	const auto* teams = at(&raw, "teams");
	if (!teams || !teams->is_array() || !std::all_of(teams->begin(), teams->end(), [](const Json& team) { return team.is_object(); })) return out;
	for (const auto& team : *teams) {
		if ((out.sprint = sprint_of(object_at(&team, "activeSprint")))) break;
	}
	return out;
}

std::vector<SprintTask> ActioSprints::tasks(const std::string& project, const std::string& sprint_id) const {
	const auto access = binding(project);
	lapilli::url::QueryList query{{"scope", "all"}, {"project", access.project_id}, {"sprint_id", sprint_id}};
	if (access.team_id && !access.team_id->empty()) query.emplace_back("team_id", *access.team_id);
	const auto rows = actio_call([&] {
		return actio::read_all_tasks([&](const std::string& path) { return request_(access, "GET", path, std::nullopt); }, query, task_row);
	});
	std::vector<SprintTask> out;
	for (const auto& row : rows) {
		out.push_back({row.at("id").get<std::string>(), row.at("title").get<std::string>(), row.at("status").get<std::string>(), text_of(row, "assigneeId"),
			text_of(row, "deadline")});
	}
	return out;
}

std::optional<SprintTaskOwner> ActioSprints::find_task(const std::string& task_id) const {
	for (const auto& project : projects_) {
		const auto access = binding_of_(project);
		if (!access) continue;
		try {
			const auto answer = request_(*access, "GET", "/api/tasks/" + encode_uri_component(task_id), std::nullopt);
			const auto* found = object_at(&answer, "task");
			const auto task = found ? task_row(*found) : std::nullopt;
			if (!task) continue;
			const auto* owner = at(&*task, "projectId");
			if (owner && !owner->is_null() && !owner->is_string()) continue;
			const auto project_id = text_of(*task, "projectId");
			if (project_id && !project_id->empty() && *project_id != access->project_id) continue;
			return SprintTaskOwner{project, text_of(*task, "assigneeId")};
		} catch (const std::exception&) {
			//このプロジェクトでは見えない。次を試す
		}
	}
	return std::nullopt;
}

void ActioSprints::set_status(const std::string& project, const std::string& task_id, const std::string& status) const {
	const auto access = binding(project);
	actio_call([&] { return request_(access, "PATCH", "/api/tasks/" + encode_uri_component(task_id), Json{{"status", status}}); });
}

std::optional<std::string> ActioSprints::task_url(const std::string& task_id) const {
	if (!web_url_) return std::nullopt;
	return without_trailing_slashes(*web_url_) + "/tasks/" + encode_uri_component(task_id);
}

} // namespace concordia::unity_hub
