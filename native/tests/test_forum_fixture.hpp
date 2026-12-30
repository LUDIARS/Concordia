// Domain: chat-platforms
// P7i: 審査の掲示 (Test Forum) のテストの共通の道具 (test_forum・test_forum_post・test_forum_sync・test_forum_admin)。
// 見る物: 表の形・状態の語とタグ・秘密値の伏せ方・Revisor の読み取り・候補と指紋・本文・Discord の面・
// 突き合わせの台本・閉じた投稿の一括削除・削除の受付の口。
// 期待値は TS 版 (src/discord/test-forum-*.ts・src/pr/revisor-test-workflow-client.ts・src/db/discord-test-surfaces-repo.ts・
// src/api/test-forum-admin.ts・src/shared/redact-secrets.ts) を native/parity/tools/test_forum.mjs で動かして書き出したもの
// (native/parity/fixtures/test_forum.json)。偽の Revisor・偽の Discord・記録するだけの面は、その道具と同じ振る舞いにしてある。
// 口の守り (管理者か loopback の内側)・旗が切のときの 503・間隔の読み方・同期 1 回分のログは C++ 版だけのテスト。
#pragma once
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

namespace test_forum_fixture {

using namespace concordia;
using namespace concordia::notify;
using lapilli::json::Json;
using lapilli::sqlite::Database;

inline constexpr std::int64_t kNowSec = 1797217200;	//2026-12-14T03:00:00Z (道具の Date.now)
inline const std::string kOpenPath = "/v1/local-prs?state=open";
inline const std::string kTerminalPath = "/v1/local-prs?view=summary";

inline const Json& fixture() {
	static const Json loaded = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/test_forum.json", std::ios::binary);
		std::stringstream text;
		text << in.rdbuf();
		return lapilli::json::parse(text.str());
	}();
	return loaded;
}

inline bool same(const Json& actual, const Json& expected, const std::string& what = {}) {
	const auto a = nlohmann::json::parse(actual.dump());
	const auto e = nlohmann::json::parse(expected.dump());
	if (a == e) return true;
	std::cerr << "mismatch " << what << "\n  actual:   " << a.dump() << "\n  expected: " << e.dump() << "\n";
	return false;
}

inline Json opt_text(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

//JS の String(number) (PR の番号は整数)
inline std::string number_text(double value) { return std::to_string(static_cast<std::int64_t>(value)); }

inline std::optional<std::string> text_or_null(const Json& value) {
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

inline Json table_shape(Database& db, const std::string& name) {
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
inline Json surface_rows(Database& db) {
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

inline lapilli::http::ClientResponse respond(int status, const std::string& body) {
	lapilli::http::ClientResponse response;
	response.status = status;
	response.body = body;
	return response;
}

inline pr::RevisorFetch fake_revisor(const std::shared_ptr<FakeRevisorState>& state) {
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

inline excubitor::Service revisor_service() {
	excubitor::Service service;
	service.code = "revisor";
	service.state = "running";
	service.port = 4100;
	return service;
}

inline std::unique_ptr<pr::TestWorkflowClient> make_client(const std::shared_ptr<FakeRevisorState>& state, const std::string& service = "default",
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

inline Json repositories_body() { return fixture().at("candidate_source").at("repositories"); }

inline std::vector<TestForumCandidate> candidates_of(const Json& rows) {
	return build_test_forum_candidates(pr::parse_open_local_prs(Json{{"pullRequests", rows}}, repositories_body()));
}

inline const std::vector<TestForumCandidate>& fixture_candidates() {
	static const auto built = candidates_of(fixture().at("candidate_source").at("pullRequests"));
	return built;
}

inline Json json_array(const std::vector<std::string>& values) {
	Json out = Json::array();
	for (const auto& value : values) out.push_back(value);
	return out;
}

inline std::vector<std::string> strings_of(const Json& list) {
	std::vector<std::string> out;
	for (const auto& item : list) out.push_back(item.get<std::string>());
	return out;
}

inline std::vector<ForumTag> tags_of(const Json& list) {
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

inline ForumChannelInfo thread_of(FakeDiscord& d, const std::string& id) {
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

inline bool spec_flag(const FakeDiscord& d, const std::string& id, const char* key) {
	const auto found = d.threads.find(id);
	return found != d.threads.end() && found->contains(key) && found->at(key).get<bool>();
}

inline ForumPort fake_port(const std::shared_ptr<FakeDiscord>& d) {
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

inline TestSurfaceRow surface_row(std::optional<std::string> controls = std::nullopt) {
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

inline TestForumTerminal merged_terminal(std::string origin, double number, std::optional<std::string> sha) {
	TestForumTerminal terminal;
	terminal.repo_origin = std::move(origin);
	terminal.pr_number = number;
	terminal.status = "merged";
	terminal.merge_commit_sha = std::move(sha);
	return terminal;
}

inline Json terminal_json(const TestForumTerminal& t) {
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

inline Json brief(const TestForumCandidate& c) {
	return Json{{"repoOrigin", c.repo_origin}, {"prNumber", c.pr_number}, {"checkStatus", c.check_status}, {"headSha", c.head_sha},
		{"headBranch", c.head_branch}, {"repoRootPath", c.repo_root_path}, {"contentHash", c.content_hash},
		{"mergeable", c.detail ? Json(c.detail->mergeable) : Json(nullptr)}};
}

inline TestForumAdapter recording_adapter(const std::shared_ptr<Recorder>& r) {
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

inline TestSurfaceRepository repository(const TempDb& temp) {
	auto db = temp.open();
	ensure_test_surface_schema(db);
	return TestSurfaceRepository(temp.open(), "", [] { return kNowSec; });
}

} // namespace test_forum_fixture
