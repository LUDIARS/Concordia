// Domain: chat-platforms
// P7i: 審査の掲示 (Test Forum)。表の形・状態の語とタグ・秘密値の伏せ方・Revisor の読み取り・候補と指紋・本文・Discord の面・
// 突き合わせの台本・閉じた投稿の一括削除・削除の受付の口。
// 期待値は TS 版 (src/discord/test-forum-*.ts・src/pr/revisor-test-workflow-client.ts・src/db/discord-test-surfaces-repo.ts・
// src/api/test-forum-admin.ts・src/shared/redact-secrets.ts) を native/parity/tools/test_forum.mjs で動かして書き出したもの
// (native/parity/fixtures/test_forum.json)。偽の Revisor・偽の Discord・記録するだけの面は、その道具と同じ振る舞いにしてある。
// 口の守り (管理者か loopback の内側)・旗が切のときの 503・間隔の読み方・同期 1 回分のログは C++ 版だけのテスト。
#include "http/test_forum_routes.hpp"
#include "notify/test_forum.hpp"
#include "notify/test_forum_discord.hpp"
#include "notify/test_forum_sync.hpp"
#include "notify/test_surfaces.hpp"
#include "pr/test_workflow.hpp"
#include "shared/redact.hpp"
#include "support/test_paths.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>

#ifdef _WIN32
#include "support/msvc/posix_shim.hpp"
#else
#include <stdlib.h>
#endif

using namespace concordia;
using namespace concordia::notify;
using lapilli::json::Json;
using lapilli::sqlite::Database;

namespace {

constexpr std::int64_t kNowSec = 1797217200;	//2026-12-14T03:00:00Z (道具の Date.now)
const std::string kOpenPath = "/v1/local-prs?state=open";
const std::string kTerminalPath = "/v1/local-prs?view=summary";

const Json& fixture() {
	static const Json loaded = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/test_forum.json", std::ios::binary);
		std::stringstream text;
		text << in.rdbuf();
		return lapilli::json::parse(text.str());
	}();
	return loaded;
}

bool same(const Json& actual, const Json& expected, const std::string& what = {}) {
	const auto a = nlohmann::json::parse(actual.dump());
	const auto e = nlohmann::json::parse(expected.dump());
	if (a == e) return true;
	std::cerr << "mismatch " << what << "\n  actual:   " << a.dump() << "\n  expected: " << e.dump() << "\n";
	return false;
}

Json opt_text(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

//JS の String(number) (PR の番号は整数)
std::string number_text(double value) { return std::to_string(static_cast<std::int64_t>(value)); }

std::optional<std::string> text_or_null(const Json& value) {
	if (!value.is_string()) return std::nullopt;
	return value.get<std::string>();
}

struct TempDb {
	std::string dir;
	std::string path;
	TempDb() {
		char pattern[] = "/tmp/concordia-p7i-forum-XXXXXX";
		dir = mkdtemp(pattern);
		path = dir + "/cc.db";
	}
	~TempDb() { std::filesystem::remove_all(dir); }
	Database open() const {
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		return Database::open(path, options);
	}
};

Json table_shape(Database& db, const std::string& name) {
	Json out = Json::object();
	{
		auto s = db.prepare("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = ?");
		s.bind_all(name);
		s.for_each([&](const lapilli::sqlite::Statement& row) { out["sql"] = row.column_optional<std::string>(0).value_or(""); });
	}
	Json columns = Json::array();
	{
		auto s = db.prepare("SELECT cid, name, type, \"notnull\", dflt_value, pk FROM pragma_table_info(?)");
		s.bind_all(name);
		s.for_each([&](const lapilli::sqlite::Statement& row) {
			const auto dflt = row.column_optional<std::string>(4);
			columns.push_back(Json{{"cid", row.column_optional<std::int64_t>(0).value_or(0)}, {"name", row.column_optional<std::string>(1).value_or("")},
				{"type", row.column_optional<std::string>(2).value_or("")}, {"notnull", row.column_optional<std::int64_t>(3).value_or(0)},
				{"dflt_value", dflt ? Json(*dflt) : Json(nullptr)}, {"pk", row.column_optional<std::int64_t>(5).value_or(0)}});
		});
	}
	out["columns"] = columns;
	Json indexes = Json::array();
	{
		auto s = db.prepare("SELECT name, sql FROM sqlite_master WHERE type = 'index' AND tbl_name = ? AND sql IS NOT NULL ORDER BY name");
		s.bind_all(name);
		s.for_each([&](const lapilli::sqlite::Statement& row) {
			indexes.push_back(Json{{"name", row.column_optional<std::string>(0).value_or("")}, {"sql", row.column_optional<std::string>(1).value_or("")}});
		});
	}
	out["indexes"] = indexes;
	return out;
}

//道具の ROW_COLUMNS を同じ順で読む
Json surface_rows(Database& db) {
	static const char* names[] = {"id", "scope", "repo_origin", "pr_number", "head_sha", "repo_root_path", "head_branch", "worktree_path", "thread_id",
		"status", "created_at", "closed_at", "close_reason", "content_hash", "run_state", "controls_message_id", "check_status"};
	static const bool integer[] = {true, false, false, true, false, false, false, false, false, false, true, true, false, false, false, false, false};
	Json rows = Json::array();
	db.prepare(
		  "SELECT id, scope, repo_origin, pr_number, head_sha, repo_root_path, head_branch, worktree_path, thread_id, status, created_at, closed_at, "
		  "close_reason, content_hash, run_state, controls_message_id, check_status FROM discord_test_surfaces ORDER BY id")
		.for_each([&](const lapilli::sqlite::Statement& s) {
			Json row = Json::object();
			for (int i = 0; i < 17; ++i) {
				if (s.column_is_null(i)) row[names[i]] = nullptr;
				else if (integer[i]) row[names[i]] = s.column_int64(i);
				else row[names[i]] = s.column_text(i);
			}
			rows.push_back(row);
		});
	return rows;
}

//---- 偽の Revisor (道具の fakeFetch と同じ) ----
struct FakeRevisorState {
	Json routes = Json::object();
	std::set<std::string> unreachable;
	std::mutex mutex;
	Json log = Json::array();
};

lapilli::http::ClientResponse respond(int status, const std::string& body) {
	lapilli::http::ClientResponse response;
	response.status = status;
	response.body = body;
	return response;
}

pr::RevisorFetch fake_revisor(const std::shared_ptr<FakeRevisorState>& state) {
	return [state](const lapilli::http::ClientRequest& request) {
		const std::string prefix = "http://127.0.0.1:4100";
		const std::string path = request.url.rfind(prefix, 0) == 0 ? request.url.substr(prefix.size()) : request.url;
		{
			const std::lock_guard lock(state->mutex);
			const auto authorization = lapilli::http::header_value(request.headers, "authorization");
			const auto actor = lapilli::http::header_value(request.headers, "x-concordia-actor");
			state->log.push_back(Json{{"url", request.url}, {"authorization", opt_text(authorization)}, {"actor", opt_text(actor)}});
		}
		if (state->unreachable.count(path)) throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::connect, "connect ECONNREFUSED");
		const auto found = state->routes.find(path);
		if (found == state->routes.end()) return respond(404, R"({"error":"not_found"})");
		const Json& route = *found;
		if (route.is_object() && route.contains("status") && route.at("status").is_number() && route.at("status").get<double>() >= 400) {
			return respond(route.at("status").get<int>(), route.contains("body") ? route.at("body").dump() : "null");
		}
		if (route.is_object() && route.contains("text")) return respond(200, "not json");
		return respond(200, route.dump());
	};
}

excubitor::Service revisor_service() {
	excubitor::Service service;
	service.code = "revisor";
	service.state = "running";
	service.port = 4100;
	return service;
}

std::unique_ptr<pr::TestWorkflowClient> make_client(const std::shared_ptr<FakeRevisorState>& state, const std::string& service = "default",
	std::optional<std::string> token = std::nullopt) {
	pr::TestWorkflowClientOptions options;
	options.find = [service]() -> std::optional<excubitor::Service> {
		if (service == "error") throw std::runtime_error("connect ECONNREFUSED");
		if (service == "null") return std::nullopt;
		return revisor_service();
	};
	options.fetch = fake_revisor(state);
	options.token = [token] { return token.value_or(""); };
	options.read_cache_ttl_ms = 0;
	return std::make_unique<pr::TestWorkflowClient>(std::move(options));
}

Json repositories_body() { return fixture().at("candidate_source").at("repositories"); }

std::vector<TestForumCandidate> candidates_of(const Json& rows) {
	return build_test_forum_candidates(pr::parse_open_local_prs(Json{{"pullRequests", rows}}, repositories_body()));
}

const std::vector<TestForumCandidate>& fixture_candidates() {
	static const auto built = candidates_of(fixture().at("candidate_source").at("pullRequests"));
	return built;
}

Json json_array(const std::vector<std::string>& values) {
	Json out = Json::array();
	for (const auto& value : values) out.push_back(value);
	return out;
}

std::vector<std::string> strings_of(const Json& list) {
	std::vector<std::string> out;
	for (const auto& item : list) out.push_back(item.get<std::string>());
	return out;
}

std::vector<ForumTag> tags_of(const Json& list) {
	std::vector<ForumTag> out;
	for (const auto& tag : list) out.push_back(ForumTag{tag.at("id").get<std::string>(), tag.at("name").get<std::string>()});
	return out;
}

//---- 偽の Discord (道具の fakeGuild と同じ記録) ----
struct FakeDiscord {
	Json forum;	//null なら無い
	Json threads = Json::object();
	Json log = Json::array();
	int next_thread = 700;
	std::map<std::string, ForumChannelInfo> made;
};

ForumChannelInfo thread_of(FakeDiscord& d, const std::string& id) {
	if (auto found = d.made.find(id); found != d.made.end()) return found->second;
	const Json& spec = d.threads.at(id);
	ForumChannelInfo info;
	info.id = id;
	info.type = spec.contains("type") ? spec.at("type").get<int>() : kChannelPublicThread;
	info.name = spec.contains("name") ? spec.at("name").get<std::string>() : "old";
	info.archived = spec.contains("archived") && spec.at("archived").get<bool>();
	if (spec.contains("appliedTags")) info.applied_tags = strings_of(spec.at("appliedTags"));
	d.made[id] = info;
	return info;
}

bool spec_flag(const FakeDiscord& d, const std::string& id, const char* key) {
	const auto found = d.threads.find(id);
	return found != d.threads.end() && found->contains(key) && found->at(key).get<bool>();
}

ForumPort fake_port(const std::shared_ptr<FakeDiscord>& d) {
	ForumPort port;
	port.fetch_channel = [d](const std::string& id) -> std::optional<ForumChannelInfo> {
		//Forum は guild の cache から読む (記録しない)
		if (!d->forum.is_null() && d->forum.at("id").get<std::string>() == id) {
			ForumChannelInfo info;
			info.id = id;
			info.type = d->forum.contains("type") ? d->forum.at("type").get<int>() : kChannelGuildForum;
			if (d->forum.contains("availableTags")) info.available_tags = tags_of(d->forum.at("availableTags"));
			return info;
		}
		if (id == "forum-1" || id.empty()) return std::nullopt;
		d->log.push_back(Json::array({"fetch", id}));
		const auto spec = d->threads.find(id);
		if (spec == d->threads.end()) return std::nullopt;
		if (spec->contains("fetchError")) throw std::runtime_error(spec->at("fetchError").get<std::string>());
		return thread_of(*d, id);
	};
	port.set_archived = [d](const std::string& id, bool archived) {
		d->log.push_back(Json::array({"setArchived", id, archived}));
		if (spec_flag(*d, id, "failArchive")) throw std::runtime_error("archive failed");
		d->made[id].archived = archived;
	};
	port.set_name = [d](const std::string& id, const std::string& name) {
		d->log.push_back(Json::array({"setName", id, name}));
		d->made[id].name = name;
	};
	port.set_applied_tags = [d](const std::string& id, const std::vector<std::string>& tags) {
		d->log.push_back(Json::array({"setAppliedTags", id, json_array(tags)}));
		d->made[id].applied_tags = tags;
	};
	port.edit_starter = [d](const std::string& id, const std::string& content) {
		if (spec_flag(*d, id, "noStarter")) return false;
		d->log.push_back(Json::array({"starter.edit", id, Json{{"content", content}, {"allowedMentions", Json{{"parse", Json::array()}}}}}));
		return true;
	};
	port.send = [d](const std::string& id, const std::string& content) {
		d->log.push_back(Json::array({"send", id, Json{{"content", content}, {"allowedMentions", Json{{"parse", Json::array()}}}, {"components", nullptr}}}));
		if (spec_flag(*d, id, "failSend")) throw std::runtime_error("send failed");
		return std::string("m900");
	};
	port.send_with_components = [d](const std::string& id, const std::string& content, const Json& components) {
		d->log.push_back(Json::array({"send", id, Json{{"content", content}, {"allowedMentions", Json{{"parse", Json::array()}}}, {"components", components.size()}}}));
		if (spec_flag(*d, id, "failSend")) throw std::runtime_error("send failed");
		return std::string("m900");
	};
	port.clear_components = [d](const std::string& id, const std::string& message_id, const std::string& content) {
		d->log.push_back(Json::array({"messages.fetch", id, message_id}));
		if (spec_flag(*d, id, "noMessage")) throw std::runtime_error("Unknown Message");
		d->log.push_back(Json::array({"message.edit", id, message_id, Json{{"content", content}, {"components", Json::array()}}}));
	};
	port.create_thread = [d](const std::string&, const std::string& name, const std::string& content, const std::optional<std::vector<std::string>>& tags) {
		d->log.push_back(Json::array({"create", Json{{"name", name}, {"message", Json{{"content", content}, {"allowedMentions", Json{{"parse", Json::array()}}}}},
												  {"appliedTags", tags ? json_array(*tags) : Json(nullptr)}}}));
		if (!d->forum.is_null() && d->forum.contains("failCreate") && d->forum.at("failCreate").get<bool>()) throw std::runtime_error("create failed");
		const std::string id = "t" + std::to_string(d->next_thread++);
		d->threads[id] = Json{{"id", id}};
		return id;
	};
	port.delete_channel = [d](const std::string& id) {
		d->log.push_back(Json::array({"delete", id}));
		if (spec_flag(*d, id, "failDelete")) throw std::runtime_error("Missing Permissions");
	};
	return port;
}


TestSurfaceRow surface_row(std::optional<std::string> controls = std::nullopt) {
	TestSurfaceRow row;
	row.id = 7;
	row.repo_origin = "LUDIARS/Concordia";
	row.pr_number = 42;
	row.head_sha = std::string(40, 'a');
	row.repo_root_path = "E:/Document/Ars/Concordia";
	row.head_branch = "feat/test-forum";
	row.thread_id = "th-1";
	row.status = "open";
	row.created_at = 1;
	row.controls_message_id = std::move(controls);
	return row;
}

TestForumTerminal merged_terminal(std::string origin, double number, std::optional<std::string> sha) {
	TestForumTerminal terminal;
	terminal.repo_origin = std::move(origin);
	terminal.pr_number = number;
	terminal.status = "merged";
	terminal.merge_commit_sha = std::move(sha);
	return terminal;
}

Json terminal_json(const TestForumTerminal& t) {
	Json out = Json::object();
	if (t.pull_request_id) out["pullRequestId"] = *t.pull_request_id;
	if (t.review_report_version) out["reviewReportVersion"] = *t.review_report_version;
	out["repoOrigin"] = t.repo_origin;
	out["prNumber"] = t.pr_number;
	out["status"] = t.status;
	out["mergeCommitSha"] = opt_text(t.merge_commit_sha);
	return out;
}

//---- 記録するだけの面 (道具の recordingAdapter と同じ) ----
struct Recorder {
	Json log = Json::array();
	std::map<std::string, int> fail;
	int next = 1;
	void failing(const std::string& method, double pr_number) {
		const auto key = method + ":" + number_text(pr_number);
		if (fail[key] > 0) {
			fail[key] -= 1;
			throw std::runtime_error(method + " failed for #" + number_text(pr_number));
		}
	}
};

Json brief(const TestForumCandidate& c) {
	return Json{{"repoOrigin", c.repo_origin}, {"prNumber", c.pr_number}, {"checkStatus", c.check_status}, {"headSha", c.head_sha},
		{"headBranch", c.head_branch}, {"repoRootPath", c.repo_root_path}, {"contentHash", c.content_hash},
		{"mergeable", c.detail ? Json(c.detail->mergeable) : Json(nullptr)}};
}

TestForumAdapter recording_adapter(const std::shared_ptr<Recorder>& r) {
	TestForumAdapter adapter;
	adapter.create = [r](const TestForumCandidate& c) {
		r->log.push_back(Json{{"method", "create"}, {"candidate", brief(c)}});
		r->failing("create", c.pr_number);
		return "thread-" + std::to_string(r->next++);
	};
	adapter.update = [r](const TestSurfaceRow& s, const TestForumCandidate& c) {
		r->log.push_back(Json{{"method", "update"}, {"surface", s.id}, {"thread", s.thread_id}, {"candidate", brief(c)}});
		r->failing("update", c.pr_number);
	};
	adapter.clear_controls = [r](const TestSurfaceRow& s) {
		r->log.push_back(Json{{"method", "clearControls"}, {"surface", s.id}, {"controls", opt_text(s.controls_message_id)}});
		r->failing("clearControls", static_cast<double>(s.pr_number));
	};
	adapter.post_status_change = [r](const TestSurfaceRow& s, const TestForumCandidate& c) {
		r->log.push_back(Json{{"method", "postStatusChange"}, {"surface", s.id}, {"runState", s.run_state}, {"candidate", brief(c)}});
		r->failing("postStatusChange", c.pr_number);
	};
	adapter.post_merged = [r](const TestSurfaceRow& s, const TestForumTerminal& t) {
		r->log.push_back(Json{{"method", "postMerged"}, {"surface", s.id}, {"terminal", terminal_json(t)}});
		r->failing("postMerged", static_cast<double>(s.pr_number));
	};
	adapter.close = [r](const TestSurfaceRow& s, const std::string& reason) {
		r->log.push_back(Json{{"method", "close"}, {"surface", s.id}, {"thread", s.thread_id}, {"reason", reason}});
		r->failing("close", static_cast<double>(s.pr_number));
	};
	return adapter;
}

TestSurfaceRepository repository(const TempDb& temp) {
	auto db = temp.open();
	ensure_test_surface_schema(db);
	return TestSurfaceRepository(temp.open(), "", [] { return kNowSec; });
}

} // namespace

LAPILLI_TEST("表の形は TS 版の移行と同じ (42・43・49〜51)") {
	TempDb temp;
	auto db = temp.open();
	ensure_test_surface_schema(db);
	LAPILLI_CHECK(same(table_shape(db, "discord_test_surfaces"), fixture().at("schema"), "schema"));
	ensure_test_surface_schema(db);
	LAPILLI_CHECK(same(table_shape(db, "discord_test_surfaces"), fixture().at("schema"), "again"));
	auto broken = temp.open();
	broken.exec("DROP TABLE discord_test_surfaces");
	broken.exec("CREATE TABLE discord_test_surfaces (id INTEGER PRIMARY KEY, thread_id TEXT)");
	LAPILLI_CHECK_THROWS_AS(ensure_test_surface_schema(broken), TestSurfaceSchemaError);
}

LAPILLI_TEST("状態の語・状態のタグ・タグの付け替えは TS 版と同じ") {
	for (const auto& c : fixture().at("labels")) {
		const auto label = check_status_label(c.at("status").get<std::string>(), text_or_null(c.at("decisionState")));
		LAPILLI_CHECK(same(Json(label), c.at("label"), "label " + c.dump()));
	}
	LAPILLI_CHECK(same(json_array(test_forum_status_tag_names()), fixture().at("tags").at("names"), "names"));
	for (const auto& c : fixture().at("tags").at("desired")) {
		const auto tags = desired_test_forum_status_tags(c.at("status").get<std::string>(), c.at("mergeable").get<bool>());
		LAPILLI_CHECK(same(json_array(tags), c.at("tags"), "desired " + c.dump()));
	}
	for (const auto& c : fixture().at("tags").at("reconcile")) {
		Json actual;
		try {
			actual = Json{{"ids", json_array(reconcile_test_forum_tag_ids(tags_of(c.at("available")), strings_of(c.at("applied")),
									  c.at("status").get<std::string>(), c.at("mergeable").get<bool>()))}};
		} catch (const std::exception& e) {
			actual = Json{{"error", e.what()}};
		}
		Json expected = c.contains("error") ? Json{{"error", c.at("error")}} : Json{{"ids", c.at("ids")}};
		LAPILLI_CHECK(same(actual, expected, "reconcile tags " + c.dump()));
	}
}

LAPILLI_TEST("秘密値の伏せ方は TS 版と同じ") {
	for (const auto& c : fixture().at("redact")) {
		LAPILLI_CHECK(same(Json(shared::redact_secrets(c.at("text").get<std::string>())), c.at("redacted"), "redact " + c.at("text").dump()));
	}
}

LAPILLI_TEST("Revisor の読み取り (一覧・終局・詳細) は TS 版と同じ") {
	for (const auto& c : fixture().at("client")) {
		const auto name = c.at("name").get<std::string>();
		auto state = std::make_shared<FakeRevisorState>();
		state->routes = c.at("routes");
		if (name == "open-unreachable") state->unreachable.insert(kOpenPath);
		const auto service = c.contains("service") ? (c.at("service").is_null() ? std::string("null") : c.at("service").get<std::string>()) : "default";
		const auto token = c.contains("token") ? text_or_null(c.at("token")) : std::nullopt;
		auto client = make_client(state, service, token);
		const auto kind = c.at("kind").get<std::string>();
		Json actual;
		try {
			if (kind == "open") {
				Json prs = Json::array();
				for (const auto& pr : client->list_open_local_prs()) prs.push_back(pr::open_local_pr_json(pr));
				actual = Json{{"prs", prs}};
			} else if (kind == "terminal") {
				Json prs = Json::array();
				for (const auto& pr : client->list_terminal_local_prs()) prs.push_back(pr::terminal_local_pr_json(pr));
				actual = Json{{"prs", prs}};
			} else {
				actual = Json{{"detail", pr::local_pr_detail_json(client->get_product_detail(c.at("id").get<std::string>()))}};
			}
		} catch (const std::exception& e) {
			actual = Json{{"error", e.what()}};
		}
		Json expected = c.contains("error") ? Json{{"error", c.at("error")}} : c.contains("prs") ? Json{{"prs", c.at("prs")}} : Json{{"detail", c.at("detail")}};
		LAPILLI_CHECK(same(actual, expected, "client " + name));
		if (c.contains("requests")) {
			auto log = state->log;
			std::sort(log.begin(), log.end(), [](const Json& a, const Json& b) { return a.at("url").get<std::string>() < b.at("url").get<std::string>(); });
			LAPILLI_CHECK(same(log, c.at("requests"), "requests " + name));
		}
	}
}

LAPILLI_TEST("一覧の読み取りは 5 秒の間 1 回に畳み、invalidate で取り直す") {
	auto state = std::make_shared<FakeRevisorState>();
	state->routes = Json{{kTerminalPath, Json{{"pullRequests", Json::array()}}}};
	std::int64_t now = 1000;
	pr::TestWorkflowClientOptions options;
	options.find = [] { return std::optional<excubitor::Service>(revisor_service()); };
	options.fetch = fake_revisor(state);
	options.now = [&now] { return now; };
	pr::TestWorkflowClient client(std::move(options));
	client.list_terminal_local_prs();
	client.list_terminal_local_prs();
	LAPILLI_CHECK_EQ(state->log.size(), 1u);
	now += pr::kTestWorkflowReadCacheTtlMs + 1;
	client.list_terminal_local_prs();
	LAPILLI_CHECK_EQ(state->log.size(), 2u);
	client.invalidate_reads();
	client.list_terminal_local_prs();
	LAPILLI_CHECK_EQ(state->log.size(), 3u);
}

LAPILLI_TEST("詳細の読み方は TS 版と同じ") {
	for (const auto& c : fixture().at("parse_detail")) {
		Json actual;
		try {
			const auto detail = pr::parse_local_pr_detail(&c.at("input"));
			actual = Json{{"detail", detail ? pr::local_pr_detail_json(*detail) : Json(nullptr)}};
		} catch (const std::exception& e) {
			actual = Json{{"error", e.what()}};
		}
		Json expected = c.contains("error") ? Json{{"error", c.at("error")}} : Json{{"detail", c.at("detail")}};
		LAPILLI_CHECK(same(actual, expected, "parse " + c.at("input").dump().substr(0, 80)));
	}
}

LAPILLI_TEST("候補と指紋・本文・スレッドの名前は TS 版と同じ") {
	const auto& candidates = fixture_candidates();
	Json built = Json::array();
	for (const auto& c : candidates) built.push_back(candidate_json(c));
	LAPILLI_CHECK(same(built, fixture().at("candidates"), "candidates"));
	std::vector<TestForumCandidate> variants(candidates.begin(), candidates.end());
	auto v = candidates[0];
	v.detail.reset();
	v.check_status = "test_ok";
	variants.push_back(v);
	v = candidates[1];
	v.detail.reset();
	variants.push_back(v);
	v = candidates[2];
	v.detail.reset();
	variants.push_back(v);
	v = candidates[0];
	v.url = "https://example.com/pr/42";
	variants.push_back(v);
	v = candidates[0];
	v.repo_origin = "plain";
	v.title = "a\n\nb\r\nc";
	variants.push_back(v);
	const auto& render = fixture().at("render");
	LAPILLI_CHECK_EQ(variants.size(), render.size());
	for (std::size_t i = 0; i < variants.size() && i < render.size(); ++i) {
		const auto& r = render[i];
		const auto what = "render " + std::to_string(i);
		LAPILLI_CHECK(same(candidate_json(variants[i]), r.at("candidate"), what + " candidate"));
		LAPILLI_CHECK(same(Json(test_forum_starter_content(variants[i])), r.at("starter"), what + " starter"));
		LAPILLI_CHECK(same(Json(test_forum_status_change_message(variants[i])), r.at("status"), what + " status"));
		LAPILLI_CHECK(same(Json(test_forum_thread_name(variants[i])), r.at("threadName"), what + " name"));
		LAPILLI_CHECK(same(Json(test_forum_merged_message(variants[i].pr_number)), r.at("merged"), what + " merged"));
	}
}

LAPILLI_TEST("Discord の面 (作成・編集・知らせ・閉じる・操作面を外す) は TS 版と同じ") {
	const auto& c = fixture_candidates();
	const auto& ok = c[0];
	const auto& failed = c[1];
	const auto& human = c[2];
	const auto& queued = c[3];
	const auto& running = c[4];
	const std::map<std::string, std::function<Json(TestForumAdapter&)>> actions = {
		{"create-all-tags", [&](TestForumAdapter& a) { return Json{{"threadId", a.create(ok)}}; }},
		{"create-failed-tags", [&](TestForumAdapter& a) { return Json{{"threadId", a.create(failed)}}; }},
		{"create-no-tags", [&](TestForumAdapter& a) { return Json{{"threadId", a.create(human)}}; }},
		{"create-missing-tag", [&](TestForumAdapter& a) { return Json{{"threadId", a.create(failed)}}; }},
		{"create-no-forum", [&](TestForumAdapter& a) { return Json{{"threadId", a.create(ok)}}; }},
		{"create-not-forum", [&](TestForumAdapter& a) { return Json{{"threadId", a.create(ok)}}; }},
		{"create-fails", [&](TestForumAdapter& a) { return Json{{"threadId", a.create(ok)}}; }},
		{"create-empty-forum-id", [&](TestForumAdapter& a) { return Json{{"threadId", a.create(ok)}}; }},
		{"update-archived-changed", [&](TestForumAdapter& a) { return a.update(surface_row(), ok), Json(nullptr); }},
		{"update-open-same", [&](TestForumAdapter& a) { return a.update(surface_row(), ok), Json(nullptr); }},
		{"update-same-tags-reordered", [&](TestForumAdapter& a) { return a.update(surface_row(), ok), Json(nullptr); }},
		{"update-no-starter", [&](TestForumAdapter& a) { return a.update(surface_row(), queued), Json(nullptr); }},
		{"update-forum-gone", [&](TestForumAdapter& a) { return a.update(surface_row(), running), Json(nullptr); }},
		{"update-missing-tag", [&](TestForumAdapter& a) { return a.update(surface_row(), human), Json(nullptr); }},
		{"update-unknown", [&](TestForumAdapter& a) { return a.update(surface_row(), ok), Json(nullptr); }},
		{"update-not-thread", [&](TestForumAdapter& a) { return a.update(surface_row(), ok), Json(nullptr); }},
		{"update-fetch-error", [&](TestForumAdapter& a) { return a.update(surface_row(), ok), Json(nullptr); }},
		{"status-archived", [&](TestForumAdapter& a) { return a.post_status_change(surface_row(), failed), Json(nullptr); }},
		{"status-open-test-ok", [&](TestForumAdapter& a) { return a.post_status_change(surface_row(), ok), Json(nullptr); }},
		{"status-private-thread", [&](TestForumAdapter& a) { return a.post_status_change(surface_row(), queued), Json(nullptr); }},
		{"status-unknown", [&](TestForumAdapter& a) { return a.post_status_change(surface_row(), ok), Json(nullptr); }},
		{"status-send-fails-archived", [&](TestForumAdapter& a) { return a.post_status_change(surface_row(), human), Json(nullptr); }},
		{"merged-archived",
			[&](TestForumAdapter& a) { return a.post_merged(surface_row(), merged_terminal("LUDIARS/Concordia", 42, std::string(40, 'f'))), Json(nullptr); }},
		{"merged-open", [&](TestForumAdapter& a) { return a.post_merged(surface_row(), merged_terminal("x", 7, std::nullopt)), Json(nullptr); }},
		{"merged-unknown", [&](TestForumAdapter& a) { return a.post_merged(surface_row(), merged_terminal("x", 7, std::nullopt)), Json(nullptr); }},
		{"close-open", [&](TestForumAdapter& a) { return a.close(surface_row(), "merged"), Json(nullptr); }},
		{"close-archived", [&](TestForumAdapter& a) { return a.close(surface_row(), "candidate-unavailable"), Json(nullptr); }},
		{"close-unknown", [&](TestForumAdapter& a) { return a.close(surface_row(), "spawn-target-updated"), Json(nullptr); }},
		{"close-fails", [&](TestForumAdapter& a) { return a.close(surface_row(), "merged"), Json(nullptr); }},
		{"clear-none", [&](TestForumAdapter& a) { return a.clear_controls(surface_row()), Json(nullptr); }},
		{"clear-archived", [&](TestForumAdapter& a) { return a.clear_controls(surface_row("c-1")), Json(nullptr); }},
		{"clear-unknown", [&](TestForumAdapter& a) { return a.clear_controls(surface_row("c-1")), Json(nullptr); }},
		{"clear-no-message", [&](TestForumAdapter& a) { return a.clear_controls(surface_row("c-1")), Json(nullptr); }},
	};
	for (const auto& k : fixture().at("discord")) {
		const auto name = k.at("name").get<std::string>();
		const auto action = actions.find(name);
		LAPILLI_CHECK(action != actions.end());
		if (action == actions.end()) continue;
		auto d = std::make_shared<FakeDiscord>();
		const auto& setup = k.at("setup");
		d->forum = setup.contains("forum") ? setup.at("forum") : Json(nullptr);
		if (setup.contains("threads")) d->threads = setup.at("threads");
		auto adapter = test_forum_discord_adapter(fake_port(d), k.at("forumId").get<std::string>());
		Json actual;
		try {
			actual = Json{{"result", action->second(adapter)}};
		} catch (const std::exception& e) {
			actual = Json{{"error", e.what()}};
		}
		Json expected = k.contains("error") && !k.at("error").is_null() ? Json{{"error", k.at("error")}} : Json{{"result", k.contains("result") ? k.at("result") : Json(nullptr)}};
		LAPILLI_CHECK(same(actual, expected, "discord " + name));
		LAPILLI_CHECK(same(d->log, k.at("log"), "discord log " + name));
	}
}

LAPILLI_TEST("突き合わせの台本は TS 版と同じ (結果・面への呼び出し・警告・表の行)") {
	for (const auto& scenario : fixture().at("reconcile")) {
		const auto name = scenario.at("name").get<std::string>();
		TempDb temp;
		auto repo = repository(temp);
		auto raw = temp.open();
		for (const auto& seed : scenario.at("seed")) {
			const auto candidate = candidates_of(Json::array({seed.at("pr")})).at(0);
			std::int64_t id = 0;
			if (seed.contains("legacy") && seed.at("legacy").get<bool>()) {
				auto s = raw.prepare(
					"INSERT INTO discord_test_surfaces (scope, repo_origin, pr_number, head_sha, thread_id, status, created_at) VALUES ('', ?, ?, ?, ?, 'open', 5)");
				s.bind_all(candidate.repo_origin, static_cast<std::int64_t>(candidate.pr_number), candidate.head_sha,
					"seed-" + number_text(candidate.pr_number));
				s.run();
				id = raw.last_insert_rowid();
			} else {
				TestSurfaceCreate create;
				create.repo_origin = candidate.repo_origin;
				create.pr_number = static_cast<std::int64_t>(candidate.pr_number);
				create.head_sha = candidate.head_sha;
				create.repo_root_path = seed.contains("rootPath") ? seed.at("rootPath").get<std::string>() : candidate.repo_root_path;
				create.head_branch = candidate.head_branch;
				create.thread_id = "seed-" + number_text(candidate.pr_number);
				id = repo.create(create).id;
			}
			if (seed.contains("sameHash") && seed.at("sameHash").get<bool>()) {
				repo.update_content(id, candidate.head_sha, candidate.content_hash, candidate.check_status);
			}
			if (seed.contains("controls")) repo.set_controls_message_id(id, seed.at("controls").get<std::string>());
			if (seed.contains("closed")) repo.close(id, seed.at("closed").get<std::string>());
		}
		std::size_t index = 0;
		for (const auto& step : scenario.at("steps")) {
			const auto what = name + " step " + std::to_string(index++);
			const auto& input = step.at("input");
			auto state = std::make_shared<FakeRevisorState>();
			state->routes[kOpenPath] = Json{{"pullRequests", input.at("open")}};
			state->routes["/v1/repositories"] = repositories_body();
			for (const auto& [id, row] : input.at("details").items()) state->routes["/v1/local-prs/" + lapilli::url::encode_uri_component(id)] = Json{{"pullRequest", row}};
			state->routes[kTerminalPath] = input.at("terminalError").get<bool>() ? Json{{"status", 502}, {"body", Json{{"error", "upstream"}}}}
																			  : Json{{"pullRequests", input.at("terminal")}};
			auto client = make_client(state);
			const auto open = client->list_open_local_prs();
			std::vector<TestForumTerminal> terminals;
			try {
				for (const auto& t : client->list_terminal_local_prs()) terminals.push_back(terminal_of(t));
			} catch (const std::exception&) {
				terminals.clear();
			}
			auto recorder = std::make_shared<Recorder>();
			for (const auto& [key, count] : input.at("fail").items()) recorder->fail[key] = count.get<int>();
			Json warns = Json::array();
			TestForumReconcileInput reconcile;
			reconcile.candidates = build_test_forum_candidates(open);
			reconcile.terminals = terminals;
			if (!scenario.at("noTerminalDetail").get<bool>()) {
				auto* c = client.get();
				reconcile.terminal_detail = [c](const std::string& id) { return c->get_product_detail(id); };
			}
			if (!scenario.at("inScope").is_null()) {
				const auto scope = strings_of(scenario.at("inScope"));
				reconcile.in_scope = [scope](const std::string& origin) { return std::find(scope.begin(), scope.end(), origin) != scope.end(); };
			}
			reconcile.surfaces = &repo;
			reconcile.adapter = recording_adapter(recorder);
			reconcile.warn = [&warns](const std::string& message) { warns.push_back(message); };
			const auto result = reconcile_test_forum(std::move(reconcile));
			LAPILLI_CHECK(same(reconcile_result_json(result), step.at("result"), what + " result"));
			LAPILLI_CHECK(same(recorder->log, step.at("log"), what + " log"));
			LAPILLI_CHECK(same(warns, step.at("warns"), what + " warns"));
			auto check = temp.open();
			LAPILLI_CHECK(same(surface_rows(check), step.at("rows"), what + " rows"));
		}
	}
}

LAPILLI_TEST("閉じた投稿の一括削除は TS 版と同じ (本社の分だけ、記録は書き換えない)") {
	TempDb temp;
	auto repo = repository(temp);
	const auto make = [&repo](std::int64_t pr, const std::string& thread, bool close_it) {
		TestSurfaceCreate create;
		create.repo_origin = "LUDIARS/Concordia";
		create.pr_number = pr;
		create.head_sha = std::string(40, 'a');
		create.repo_root_path = "/r";
		create.head_branch = "b";
		create.thread_id = thread;
		const auto row = repo.create(create);
		if (close_it) repo.close(row.id, "merged");
	};
	make(1, "p-1", true);
	make(2, "p-2", true);
	make(3, "p-3", false);
	make(4, "p-4", true);
	make(5, "p-5", true);
	temp.open().exec(
		"INSERT INTO discord_test_surfaces (scope, repo_origin, pr_number, head_sha, thread_id, status, created_at) VALUES ('glab', 'x', 9, 'h', 'p-9', 'closed', 1)");
	auto d = std::make_shared<FakeDiscord>();
	d->forum = Json(nullptr);
	d->threads = Json{{"p-1", Json{{"id", "p-1"}}}, {"p-3", Json{{"id", "p-3"}}}, {"p-4", Json{{"id", "p-4"}, {"fetchError", "rate limited"}}},
		{"p-5", Json{{"id", "p-5"}, {"failDelete", true}}}};
	Json lines = Json::array();
	const auto result = purge_closed_test_threads(fake_port(d), repo, [&lines](const std::string& m) { lines.push_back(Json::array({"info", m})); },
		[&lines](const std::string& m) { lines.push_back(Json::array({"warn", m})); });
	const auto& expected = fixture().at("purge");
	LAPILLI_CHECK(same(Json{{"deleted", result.deleted}, {"missing", result.missing}, {"failed", result.failed}}, expected.at("result"), "purge result"));
	LAPILLI_CHECK(same(d->log, expected.at("log"), "purge log"));
	LAPILLI_CHECK(same(lines, expected.at("lines"), "purge lines"));
	auto check = temp.open();
	LAPILLI_CHECK_EQ(surface_rows(check).size(), 6u);
}

LAPILLI_TEST("削除の受付の口は TS 版と同じ (検査・202 の本文・受け付けた会社)") {
	std::vector<Json> emitted;
	http::TestForumRouteDeps deps;
	deps.enabled = true;
	deps.request_purge = [&emitted](const std::optional<std::string>& id) { emitted.push_back(opt_text(id)); };
	for (const auto& c : fixture().at("route")) {
		lapilli::http::ServerRequest request;
		request.method = "POST";
		request.path = "/v1/discord/test-forum/purge-closed";
		request.body = c.at("input").get<std::string>();
		request.remote_address = "127.0.0.1";
		const auto before = emitted.size();
		const auto response = http::handle_test_forum_admin(deps, request, http::RequestContext{});
		LAPILLI_CHECK(response.has_value());
		if (!response) continue;
		const auto what = "route " + request.body.substr(0, 40);
		LAPILLI_CHECK_EQ(response->status, c.at("status").get<int>());
		LAPILLI_CHECK(same(lapilli::json::parse(response->body), c.at("body"), what));
		Json got = Json::array();
		for (std::size_t i = before; i < emitted.size(); ++i) got.push_back(emitted[i]);
		Json want = Json::array();
		for (const auto& e : c.at("emitted")) want.push_back(e.at("subsidiary_id"));
		LAPILLI_CHECK(same(got, want, what + " emitted"));
	}
}

LAPILLI_TEST("削除の受付の口の守り: 公開側は 403、旗が切なら 503、POST 以外は 405、ほかの道は通さない") {
	http::TestForumRouteDeps deps;
	int called = 0;
	deps.enabled = true;
	deps.request_purge = [&called](const std::optional<std::string>&) { ++called; };
	lapilli::http::ServerRequest request;
	request.method = "POST";
	request.path = "/v1/discord/test-forum/purge-closed";
	request.body = R"({"subsidiary_id":null})";
	request.remote_address = "127.0.0.1";
	http::RequestContext outside;
	outside.public_side = true;
	auto response = http::handle_test_forum_admin(deps, request, outside);
	LAPILLI_CHECK(response && response->status == 403);
	request.remote_address = "10.0.0.5";
	response = http::handle_test_forum_admin(deps, request, http::RequestContext{});
	LAPILLI_CHECK(response && response->status == 403);
	http::RequestContext admin;
	admin.public_side = true;
	admin.viewer.is_admin = true;
	response = http::handle_test_forum_admin(deps, request, admin);
	LAPILLI_CHECK(response && response->status == 202);
	LAPILLI_CHECK_EQ(called, 1);
	request.remote_address = "127.0.0.1";
	deps.enabled = false;
	response = http::handle_test_forum_admin(deps, request, http::RequestContext{});
	LAPILLI_CHECK(response && response->status == 503);
	deps.enabled = true;
	request.method = "GET";
	response = http::handle_test_forum_admin(deps, request, http::RequestContext{});
	LAPILLI_CHECK(response && response->status == 405);
	request.path = "/v1/discord/test-forum";
	LAPILLI_CHECK(!http::handle_test_forum_admin(deps, request, http::RequestContext{}).has_value());
	LAPILLI_CHECK_EQ(called, 1);
}

LAPILLI_TEST("同期の間隔の読み方 (CONCORDIA_DISCORD_TEST_FORUM_RECONCILE_SEC)") {
	LAPILLI_CHECK_EQ(read_test_forum_reconcile_sec(std::nullopt), 300);
	LAPILLI_CHECK_EQ(read_test_forum_reconcile_sec(std::string(" ")), 300);
	LAPILLI_CHECK_EQ(read_test_forum_reconcile_sec(std::string("0")), 0);
	LAPILLI_CHECK_EQ(read_test_forum_reconcile_sec(std::string("-3")), 0);
	LAPILLI_CHECK_EQ(read_test_forum_reconcile_sec(std::string("2")), 5);
	LAPILLI_CHECK_EQ(read_test_forum_reconcile_sec(std::string("90.7")), 90);
	LAPILLI_CHECK_THROWS_AS(read_test_forum_reconcile_sec(std::string("5m")), std::invalid_argument);
}

LAPILLI_TEST("同期 1 回分: 終局の一覧が読めなくても続け、上流の文は書かない。一覧が読めなければ投げる") {
	TempDb temp;
	auto repo = repository(temp);
	auto state = std::make_shared<FakeRevisorState>();
	state->routes[kOpenPath] = Json{{"pullRequests", fixture().at("candidate_source").at("pullRequests")}};
	state->routes["/v1/repositories"] = repositories_body();
	state->routes[kTerminalPath] = Json{{"status", 502}, {"body", Json{{"error", "secret path /home/x token=abc"}}}};
	auto client = make_client(state);
	auto recorder = std::make_shared<Recorder>();
	std::vector<std::string> infos;
	std::vector<std::string> warns;
	TestForumSyncDeps deps;
	deps.source = client->source();
	deps.surfaces = &repo;
	deps.adapter = recording_adapter(recorder);
	deps.info = [&infos](const std::string& m) { infos.push_back(m); };
	deps.warn = [&warns](const std::string& m) { warns.push_back(m); };
	deps.now_ms = [] { return std::int64_t{5000}; };
	const auto result = run_test_forum_sync(deps, "boot");
	LAPILLI_CHECK_EQ(result.created, static_cast<int>(fixture_candidates().size()));
	LAPILLI_CHECK_EQ(warns.size(), 1u);
	LAPILLI_CHECK_EQ(warns.at(0), std::string("test-forum boot terminal PR lookup failed; continuing without terminal status"));
	LAPILLI_CHECK_EQ(infos.size(), 1u);
	LAPILLI_CHECK(infos.at(0).rfind("test-forum boot reconcile: scanned=0 kept=0 updated=0 created=", 0) == 0);
	LAPILLI_CHECK(infos.at(0).find("terminal=0 ") != std::string::npos);
	LAPILLI_CHECK(infos.at(0).find("durationMs=0") != std::string::npos);
	state->routes[kOpenPath] = Json{{"status", 500}, {"body", Json{{"error", "boom"}}}};
	LAPILLI_CHECK_THROWS(run_test_forum_sync(deps, "periodic"));
}
