// Domain: governance
// P7d: GitHub PR のキュー (pr_records・gh の取り込みと同期・Markdown・チャンネルの投稿)・Revisor local PR の読み取り・口・
// Discord の /prs と /rv-prs・Slack の /concordia prs。
// 期待値は TS 版 (src/db/pr-records-repo.ts・pr/queue.ts・render.ts・normalize.ts・full-sync.ts・reconcile.ts・revisor-client.ts・
// revisor-http.ts・revisor-endpoint.ts・revisor-config.ts・local-pr-listing.ts・revisor-listing-overlay.ts・api/prs.ts・
// api/revisor-admin.ts・discord/commands/prs.ts・rv-prs.ts・discord/pr-queue-channel.ts・slack/slash.ts) を
// native/parity/tools/prs.mjs で動かして書き出したもの (native/parity/fixtures/prs.json)。
// 同じ入力で C++ 版の答えが同じかを見る (口の本文は一字一句)
#include "excubitor/client.hpp"
#include "http/pr_routes.hpp"
#include "notify/discord_commands.hpp"
#include "pr/channel.hpp"
#include "pr/commands.hpp"
#include "pr/gh.hpp"
#include "pr/local_listing.hpp"
#include "pr/normalize.hpp"
#include "pr/queue.hpp"
#include "pr/records.hpp"
#include "pr/revisor.hpp"
#include "pr/revisor_config.hpp"
#include "pr/sync.hpp"
#include "shared/periodic.hpp"
#include "shared/repo_origin.hpp"
#include "shared/secret_box.hpp"
#include "support/test_paths.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>

#ifdef _WIN32
#include "support/msvc/posix_shim.hpp"
#else
#include <stdlib.h>
#endif

using namespace concordia;
using namespace concordia::pr;
using lapilli::json::Json;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using lapilli::http::ServerRequest;
using lapilli::sqlite::Database;

namespace {

const Json& fixture() {
	static const Json loaded = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/prs.json", std::ios::binary);
		std::stringstream text;
		text << in.rdbuf();
		return lapilli::json::parse(text.str());
	}();
	return loaded;
}

//鍵の順を問わずに比べる。違えば両方を出す
bool same(const Json& actual, const Json& expected, const std::string& what = {}) {
	const auto a = nlohmann::json::parse(actual.dump());
	const auto e = nlohmann::json::parse(expected.dump());
	if (a == e) return true;
	std::cerr << "mismatch " << what << "\n  actual:   " << a.dump() << "\n  expected: " << e.dump() << "\n";
	return false;
}

bool same_text(const std::string& actual, const std::string& expected, const std::string& what = {}) {
	if (actual == expected) return true;
	std::cerr << "mismatch " << what << "\n  actual:   " << actual << "\n  expected: " << expected << "\n";
	return false;
}

Database memory_db() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	auto db = Database::open(":memory:", options);
	ensure_pr_schema(db);
	return db;
}

std::optional<std::string> ostr(const Json& object, const char* key) {
	const auto found = object.find(key);
	if (found == object.end() || !found->is_string()) return std::nullopt;
	return found->get<std::string>();
}

Patch<std::string> pstr(const Json& object, const char* key) {
	const auto found = object.find(key);
	if (found == object.end()) return std::nullopt;
	if (found->is_null()) return std::optional<std::string>();
	return std::optional<std::string>(found->get<std::string>());
}

Patch<std::int64_t> pint(const Json& object, const char* key) {
	const auto found = object.find(key);
	if (found == object.end()) return std::nullopt;
	if (found->is_null()) return std::optional<std::int64_t>();
	return std::optional<std::int64_t>(found->get<std::int64_t>());
}

UpsertInput upsert_input(const Json& args) {
	UpsertInput input;
	input.repo_origin = args.at("repo_origin").get<std::string>();
	input.number = args.at("number").get<std::int64_t>();
	input.title = ostr(args, "title");
	input.url = ostr(args, "url");
	input.head_branch = ostr(args, "head_branch");
	input.head_sha = ostr(args, "head_sha");
	input.base_branch = ostr(args, "base_branch");
	input.repo_path = ostr(args, "repo_path");
	input.author_session_id = ostr(args, "author_session_id");
	input.persona_id = ostr(args, "persona_id");
	input.persona_name = ostr(args, "persona_name");
	return input;
}

ReconcileInput reconcile_input(const Json& args) {
	ReconcileInput input;
	input.repo_origin = args.at("repo_origin").get<std::string>();
	input.number = args.at("number").get<std::int64_t>();
	input.title = ostr(args, "title");
	input.url = pstr(args, "url");
	input.head_branch = pstr(args, "head_branch");
	input.head_sha = pstr(args, "head_sha");
	input.base_branch = pstr(args, "base_branch");
	input.state = ostr(args, "state");
	input.ci_status = ostr(args, "ci_status");
	input.review_state = ostr(args, "review_state");
	input.additions = pint(args, "additions");
	input.deletions = pint(args, "deletions");
	input.changed_files = pint(args, "changed_files");
	input.merged_at = pint(args, "merged_at");
	input.closed_at = pint(args, "closed_at");
	return input;
}

ListOptions list_options(const Json& args) {
	ListOptions options;
	if (const auto states = args.find("states"); states != args.end()) {
		for (const auto& state : *states) options.states.push_back(state.get<std::string>());
	}
	options.repo_origin = ostr(args, "repo_origin");
	options.author_session_id = ostr(args, "author_session_id");
	if (const auto limit = args.find("limit"); limit != args.end()) options.limit = limit->get<std::int64_t>();
	return options;
}

//TS 版の rowsOf (SELECT * ... ORDER BY id)
Json rows_of(PrRecordsRepository& repo) {
	ListOptions all;
	all.limit = 500;
	auto rows = repo.list(all);
	std::sort(rows.begin(), rows.end(), [](const PrRecord& a, const PrRecord& b) { return a.id < b.id; });
	return records_json(rows);
}

std::optional<std::string> opt_text(const Json& value) {
	return value.is_null() ? std::optional<std::string>() : std::optional<std::string>(value.get<std::string>());
}

//prs.mjs の seededRepo と同じ入れ方: [repo, number, title, review, ci, state, updated, author, url, merged_at]
void seed_queue_rows(Database& db, const Json& seeds) {
	for (const auto& s : seeds) {
		auto statement = db.prepare(
			"INSERT INTO pr_records (repo_origin, number, title, url, state, ci_status, review_state, author_session_id, created_at, updated_at, merged_at)"
			" VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
		const auto updated = s[6].get<std::int64_t>();
		statement.bind(1, s[0].get<std::string>());
		statement.bind(2, s[1].get<std::int64_t>());
		statement.bind(3, s[2].get<std::string>());
		statement.bind(4, opt_text(s[8]));
		statement.bind(5, s[5].get<std::string>());
		statement.bind(6, s[4].get<std::string>());
		statement.bind(7, s[3].get<std::string>());
		statement.bind(8, opt_text(s[7]));
		statement.bind(9, updated - 100);
		statement.bind(10, updated);
		statement.bind(11, s[9].is_null() ? std::optional<std::int64_t>() : std::optional<std::int64_t>(s[9].get<std::int64_t>()));
		statement.run();
	}
}

std::unique_ptr<PrRecordsRepository> queue_repo(const Json& seeds, std::int64_t now) {
	auto db = memory_db();
	seed_queue_rows(db, seeds);
	return std::make_unique<PrRecordsRepository>(std::move(db), [now] { return now; });
}

std::vector<LocalPr> local_prs(const Json& items) {
	std::vector<LocalPr> out;
	for (const auto& item : items) {
		if (auto pr = to_local_pr(item)) out.push_back(std::move(*pr));
	}
	return out;
}

ServerRequest get_request(const std::string& url) {
	ServerRequest request;
	request.method = "GET";
	request.target = url;
	const auto question = url.find('?');
	request.path = url.substr(0, question);
	request.query = question == std::string::npos ? std::string() : url.substr(question + 1);
	request.remote_address = "127.0.0.1";
	return request;
}

//口を呼ぶ (TS 版の callRouter と同じく status と本文の文字列を比べる)
bool route_matches(const http::PrRouteDeps& deps, const std::string& url, const Json& expected, const std::string& what) {
	const auto response = http::handle_prs(deps, get_request(url), http::RequestContext{});
	if (!response) {
		std::cerr << "no route " << url << "\n";
		return false;
	}
	const bool status_ok = response->status == expected.at("status").get<int>();
	const bool body_ok = same_text(response->body, expected.at("body").get<std::string>(), what + " " + url);
	if (!status_ok) std::cerr << "status " << url << ": " << response->status << " vs " << expected.at("status") << "\n";
	return status_ok && body_ok;
}

LocalGet local_get(const http::PrRouteDeps& deps) {
	return [&deps](const std::string& path, const std::string& query) {
		const auto response = http::handle_prs(deps, get_request(query.empty() ? path : path + "?" + query), http::RequestContext{});
		if (!response) return LocalResponse{404, R"({"error":"not_found"})"};
		return LocalResponse{response->status, response->body};
	};
}

struct TempDir {
	std::filesystem::path path;
	TempDir() {
		std::string pattern = (std::filesystem::temp_directory_path() / "cc-pr-test-XXXXXX").string();
		path = mkdtemp(pattern.data());
	}
	~TempDir() {
		std::error_code ignored;
		std::filesystem::remove_all(path, ignored);
	}
	TempDir(const TempDir&) = delete;
	TempDir& operator=(const TempDir&) = delete;
};

lapilli::sqlite::OpenOptions create_options() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return options;
}

} // namespace

LAPILLI_TEST("schema: TS 版の移行を当てた形と同じ表・列・索引を作り、足りない表は断る") {
	auto db = memory_db();
	ensure_pr_schema(db);	//2 回目は何もしない
	const auto& want = fixture().at("schema");
	auto sql_of = [&db](const char* sql) {
		auto statement = db.prepare(sql);
		return statement.first([](const lapilli::sqlite::Statement& s) { return s.column_text(0); }).value_or("");
	};
	LAPILLI_CHECK(same_text(sql_of("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = 'pr_records'"),
		want.at("pr_records").at("sql").get<std::string>(), "pr_records sql"));
	LAPILLI_CHECK(same_text(sql_of("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = 'revisor_config'"),
		want.at("revisor_config").at("sql").get<std::string>(), "revisor_config sql"));
	Json indexes = Json::array();
	{
		auto statement = db.prepare(
			"SELECT name, sql FROM sqlite_master WHERE type = 'index' AND tbl_name = 'pr_records' AND sql IS NOT NULL ORDER BY name");
		statement.for_each([&indexes](const lapilli::sqlite::Statement& s) {
			Json row = Json::object();
			row["name"] = s.column_text(0);
			row["sql"] = s.column_text(1);
			indexes.push_back(std::move(row));
		});
	}
	LAPILLI_CHECK(same(indexes, want.at("pr_records").at("indexes"), "indexes"));
	std::vector<std::string> columns;
	for (const auto& column : want.at("pr_records").at("columns")) columns.push_back(column.at("name").get<std::string>());
	LAPILLI_CHECK(db.table_columns("pr_records") == columns);

	//列の足りない pr_records は直さずに断る
	auto old = Database::open(":memory:", create_options());
	old.exec("CREATE TABLE pr_records (id INTEGER PRIMARY KEY, repo_origin TEXT, number INTEGER)");
	LAPILLI_CHECK_THROWS_AS(ensure_pr_schema(old), PrSchemaError);
}

LAPILLI_TEST("normalize: owner/repo の判定・repo_origin の正規化・PR の URL") {
	for (const auto& item : fixture().at("normalize")) {
		const auto input = item.at("input").get<std::string>();
		LAPILLI_CHECK(is_owner_repo(input) == item.at("is_owner_repo").get<bool>());
		LAPILLI_CHECK(same_text(shared::normalize_repo_origin(input), item.at("normalized").get<std::string>(), "normalize " + input));
		const auto url = pr_url_for(input, 7);
		LAPILLI_CHECK(same(url ? Json(*url) : Json(nullptr), item.at("url"), "url " + input));
	}
}

LAPILLI_TEST("records: upsert・reconcile・一覧の台本が TS 版と同じ行を返す") {
	std::int64_t now = 0;
	PrRecordsRepository repo(memory_db(), [&now] { return now; });
	for (const auto& step : fixture().at("records")) {
		now = step.at("now").get<std::int64_t>();
		const auto op = step.at("op").get<std::string>();
		const auto& args = step.at("args");
		Json result;
		if (op == "upsertFromStat") {
			result = record_json(repo.upsert_from_stat(upsert_input(args)));
		} else if (op == "reconcile") {
			result = repo.reconcile(reconcile_input(args));
		} else if (op == "findByKey") {
			const auto row = repo.find_by_key(args[0].get<std::string>(), args[1].get<std::int64_t>());
			result = row ? record_json(*row) : Json(nullptr);
		} else if (op == "listActive") {
			result = records_json(repo.list_active());
		} else if (op == "listRecentlyMerged") {
			result = records_json(repo.list_recently_merged(args.get<std::int64_t>()));
		} else if (op == "list") {
			result = records_json(repo.list(list_options(args)));
		} else if (op == "distinctActiveOrigins") {
			result = Json::array();
			for (const auto& origin : repo.distinct_active_origins()) result.push_back(origin);
		}
		LAPILLI_CHECK(same(result, step.at("result"), op + " @" + std::to_string(now)));
	}
}

LAPILLI_TEST("queue: 振り分け・キュー・Markdown が TS 版と同じ") {
	const auto& want = fixture().at("queue");
	const auto now = want.at("now").get<std::int64_t>();
	for (const auto& item : want.at("buckets")) {
		const auto review = item.at("review_state").is_null() ? std::string() : item.at("review_state").get<std::string>();
		LAPILLI_CHECK(same_text(bucket_name(bucket_of(review)), item.at("bucket").get<std::string>(), "bucket " + review));
	}
	std::map<std::string, PrQueue> queues;
	std::map<std::string, std::unique_ptr<PrRecordsRepository>> repos;
	for (const auto* name : {"seeded", "many", "empty"}) repos[name] = queue_repo(want.at("seeds").at(name), now);
	queues["seeded"] = build_queue(*repos["seeded"], now);
	queues["many"] = build_queue(*repos["many"], now);
	queues["empty"] = build_queue(*repos["empty"], now);
	queues["seeded_merged_limit_1"] = build_queue(*repos["seeded"], now, 1);
	for (const auto& [name, queue] : queues) LAPILLI_CHECK(same(queue_json(queue), want.at("results").at(name), "queue " + name));
	for (const auto& render : want.at("renders")) {
		const auto& options = render.at("options");
		RenderOptions o;
		if (options.contains("heading")) o.heading = options.at("heading").get<std::string>();
		if (options.contains("perSection")) o.per_section = options.at("perSection").get<std::size_t>();
		if (options.contains("mergedLimit")) o.merged_limit = options.at("mergedLimit").get<std::size_t>();
		if (options.contains("allActiveLimit")) o.all_active_limit = options.at("allActiveLimit").get<std::size_t>();
		if (options.contains("showTimestamp")) o.show_timestamp = options.at("showTimestamp").get<bool>();
		if (options.contains("mention")) {
			o.mention_for = [](const PrRecord& row) -> std::optional<std::string> {
				if (!row.author_session_id) return std::nullopt;
				return "<#chan-" + *row.author_session_id + ">";
			};
		}
		const auto name = render.at("queue").get<std::string>();
		LAPILLI_CHECK(same_text(render_queue_markdown(queues.at(name), o), render.at("markdown").get<std::string>(), "render " + name + options.dump()));
	}
}

LAPILLI_TEST("channel: チャンネルの本文 (作成者のチャンネルへのリンク・2000 字の切り詰め) と投稿の出し直し") {
	const auto& want = fixture().at("channel_snapshots");
	const auto now = want.at("now").get<std::int64_t>();
	const auto& seeds = fixture().at("queue").at("seeds");
	for (const auto& item : want.at("items")) {
		const auto name = item.at("name").get<std::string>();
		const auto repo = queue_repo(name == "long" ? item.at("seeds") : seeds.at(name), now);
		std::vector<std::string> asked;
		const auto& channels = item.at("channels");
		const auto content = queue_channel_content(build_queue(*repo, now), [&](const std::string& session) -> std::optional<std::string> {
			asked.push_back(session);
			const auto found = channels.find(session);
			if (found == channels.end() || found->is_null()) return std::nullopt;
			return found->get<std::string>();
		});
		LAPILLI_CHECK(same_text(content, item.at("content").get<std::string>(), "channel " + name));
		LAPILLI_CHECK(same(Json(asked), item.at("asked"), "asked " + name));
	}

	//投稿: TS 版の fetch → edit を C++ 版は edit 1 回にまとめる (消えていれば edit は false)。fetch の記録を除いて比べる
	for (const auto& item : fixture().at("channel_upsert")) {
		const auto name = item.at("name").get<std::string>();
		Json calls = Json::array();
		std::map<std::string, std::string> config;
		if (!item.at("stored").is_null()) config[kPrQueueMessageKey] = item.at("stored").get<std::string>();
		QueueChannelPorts ports;
		ports.config_get = [&](const std::string& key) -> std::optional<std::string> {
			const auto found = config.find(key);
			return found == config.end() ? std::nullopt : std::optional<std::string>(found->second);
		};
		ports.config_set = [&](const std::string& key, const std::string& value) {
			calls.push_back(Json{{"op", "set"}, {"key", key}, {"value", value}});
			config[key] = value;
		};
		ports.edit = [&](const std::string& channel, const std::string& id, const std::string& content) {
			LAPILLI_CHECK(channel == "chan-1");
			if (name == "gone") return false;
			calls.push_back(Json{{"op", "edit"}, {"id", id}, {"payload", Json{{"content", content}}}});
			return name != "edit_fails";
		};
		ports.send = [&](const std::string&, const std::string& content) -> std::optional<std::string> {
			calls.push_back(Json{{"op", "send"}, {"payload", Json{{"content", content}}}});
			return std::string("m-new");
		};
		LAPILLI_CHECK(upsert_queue_channel_message(ports, "chan-1", "本文"));
		Json expected = Json::array();
		for (const auto& call : item.at("calls")) {
			if (call.at("op") != "fetch") expected.push_back(call);
		}
		LAPILLI_CHECK(same(calls, expected, "upsert " + name));
	}

	//TS 版 readOptionalIntEnv(name, 0, 1): 空・0 以下は 0 (使わない)、ほかは切り下げて 1 以上。数でなければ C++ 版は起動しない
	LAPILLI_CHECK(read_queue_refresh_minutes(std::nullopt) == 0);
	LAPILLI_CHECK(read_queue_refresh_minutes(std::string("  ")) == 0);
	LAPILLI_CHECK(read_queue_refresh_minutes(std::string("0")) == 0);
	LAPILLI_CHECK(read_queue_refresh_minutes(std::string("-3")) == 0);
	LAPILLI_CHECK(read_queue_refresh_minutes(std::string("0.5")) == 1);
	LAPILLI_CHECK(read_queue_refresh_minutes(std::string("5.9")) == 5);
	LAPILLI_CHECK_THROWS(read_queue_refresh_minutes(std::string("abc")));
	LAPILLI_CHECK_THROWS(read_queue_refresh_minutes(std::string("Infinity")));
}

LAPILLI_TEST("channel: refresh はチャンネルが決まっていなければ出さず、決まっていれば作成者のチャンネルを引いて出す") {
	const auto repo = queue_repo(fixture().at("queue").at("seeds").at("seeded"), 1765681200);
	TempDir dir;
	const auto path = (dir.path / "c.db").string();
	auto channels_db = Database::open(path, create_options());
	SessionChannels none(Database::open(path, create_options()));
	LAPILLI_CHECK(!none.channel_for("s-a"));	//表が無い
	channels_db.exec("CREATE TABLE discord_session_channels (session_id TEXT PRIMARY KEY, channel_id TEXT NOT NULL, status TEXT NOT NULL)");
	channels_db.exec("INSERT INTO discord_session_channels VALUES ('s-a', '111', 'active'), ('s-b', '222', 'ended')");
	SessionChannels channels(Database::open(path, create_options()));
	LAPILLI_CHECK(channels.channel_for("s-a") == std::optional<std::string>("111"));
	LAPILLI_CHECK(!channels.channel_for("s-b"));
	LAPILLI_CHECK(!channels.channel_for("s-x"));

	std::map<std::string, std::string> config;
	std::vector<std::string> sent;
	std::vector<std::string> warnings;
	QueueChannelRefresh refresh;
	refresh.repo = repo.get();
	refresh.ports.config_get = [&](const std::string& key) -> std::optional<std::string> {
		const auto found = config.find(key);
		return found == config.end() ? std::nullopt : std::optional<std::string>(found->second);
	};
	refresh.ports.config_set = [&](const std::string& key, const std::string& value) { config[key] = value; };
	refresh.ports.edit = [](const std::string&, const std::string&, const std::string&) { return false; };
	refresh.ports.send = [&](const std::string& channel, const std::string& content) -> std::optional<std::string> {
		sent.push_back(channel + "|" + content);
		return std::string("m-1");
	};
	refresh.channel_for = [&channels](const std::string& session) { return channels.channel_for(session); };
	refresh.now_sec = [] { return std::int64_t{1765681200}; };
	refresh.warn = [&](const std::string& w) { warnings.push_back(w); };
	refresh_queue_channel(refresh);
	LAPILLI_CHECK(sent.empty() && warnings.size() == 1u);
	config[kPrQueueChannelKey] = "chan-9";
	refresh_queue_channel(refresh);
	LAPILLI_CHECK(sent.size() == 1u);
	LAPILLI_CHECK(sent[0].rfind("chan-9|", 0) == 0);
	LAPILLI_CHECK(sent[0].find("<#111>") != std::string::npos);
	LAPILLI_CHECK(config[kPrQueueMessageKey] == "m-1");
}

LAPILLI_TEST("full-sync: gh search prs の読み方・argv・取り込み (TS 版と同じ行)") {
	for (const auto& item : fixture().at("parse_search_prs")) {
		Json result = Json::array();
		for (const auto& pr : parse_search_prs(item.at("stdout").get<std::string>())) result.push_back(searched_json(pr));
		LAPILLI_CHECK(same(result, item.at("result"), "parse " + item.at("stdout").get<std::string>()));
	}
	for (const auto& item : fixture().at("full_sync")) {
		const auto name = item.at("name").get<std::string>();
		const auto& env = item.at("env");
		//C++ 版は CONCORDIA_PR_FULL_SYNC_ENABLED=1 のときだけ回す (TS 版は未設定でも回した)
		const EnvReader reader = [&env](const char* key) -> std::optional<std::string> {
			if (const auto found = env.find(key); found != env.end()) return found->get<std::string>();
			if (std::string(key) == "CONCORDIA_PR_FULL_SYNC_ENABLED") return std::string("1");
			return std::nullopt;
		};
		FullSyncConfig config;
		if (name == "limit_text") {
			//TS 版は数でない値を既定 (300) に戻した。C++ 版は起動しない
			LAPILLI_CHECK_THROWS_AS(read_full_sync_config(reader), PrSyncConfigError);
			config.enabled = true;
		} else {
			config = read_full_sync_config(reader);
		}
		auto db = memory_db();
		db.exec("INSERT INTO pr_records (repo_origin, number, title, state, ci_status, review_state, created_at, updated_at)"
				" VALUES ('LUDIARS/Concordia', 1, '既にある (古い題名)', 'open', 'unknown', 'none', 10, 10)");
		PrRecordsRepository repo(std::move(db), [] { return std::int64_t{2000}; });
		Json calls = Json::array();
		const auto& table = item.at("table");
		const bool with_gh = item.at("with_gh").get<bool>();
		const GhRun run = [&](const std::vector<std::string>& args, std::chrono::milliseconds, std::size_t) -> std::string {
			if (!with_gh) throw GhError("spawn gh ENOENT");
			calls.push_back(Json(args));
			std::string key;
			for (const auto& arg : args) key += (key.empty() ? "" : " ") + arg;
			for (const auto& entry : table) {
				if (key.find(entry.at("match").get<std::string>()) == std::string::npos) continue;
				const int exit = entry.value("exit", 0);
				if (exit != 0) throw GhError("gh exited with code " + std::to_string(exit));
				return entry.at("stdout").get<std::string>();
			}
			throw GhError("gh exited with code 1");
		};
		int changed = 0;
		const auto result = run_full_sync(repo, run, config, [](const std::string&) {}, [&changed] { ++changed; });
		LAPILLI_CHECK(same(Json{{"found", result.found}, {"inserted", result.inserted}}, item.at("result"), "full-sync " + name));
		LAPILLI_CHECK(same(calls, item.at("calls"), "calls " + name));
		LAPILLI_CHECK(same(rows_of(repo), item.at("rows"), "rows " + name));
		LAPILLI_CHECK(changed == (result.inserted > 0 ? 1 : 0));
	}
	//設定の読み方
	const auto config_of = [](std::map<std::string, std::string> env) {
		return read_full_sync_config([env](const char* key) -> std::optional<std::string> {
			const auto found = env.find(key);
			return found == env.end() ? std::nullopt : std::optional<std::string>(found->second);
		});
	};
	LAPILLI_CHECK(!config_of({}).enabled);
	LAPILLI_CHECK(config_of({{"CONCORDIA_PR_FULL_SYNC_ENABLED", "1"}}).minutes == 15);
	LAPILLI_CHECK(config_of({{"CONCORDIA_PR_FULL_SYNC_ENABLED", "1"}, {"CONCORDIA_PR_FULL_SYNC_MIN", "1"}}).minutes == 2);
	LAPILLI_CHECK(config_of({{"CONCORDIA_PR_FULL_SYNC_ENABLED", "1"}, {"CONCORDIA_PR_FULL_SYNC_MIN", "0"}}).minutes == 15);
	LAPILLI_CHECK_THROWS_AS(config_of({{"CONCORDIA_PR_FULL_SYNC_ENABLED", "yes"}}), PrSyncConfigError);
	LAPILLI_CHECK_THROWS_AS(config_of({{"CONCORDIA_PR_FULL_SYNC_ENABLED", "1"}, {"CONCORDIA_PR_FULL_SYNC_MIN", "x"}}), PrSyncConfigError);
	LAPILLI_CHECK_THROWS_AS(config_of({{"CONCORDIA_PR_FULL_SYNC_ENABLED", "1"}, {"CONCORDIA_PR_FULL_SYNC_MIN", "Infinity"}}), PrSyncConfigError);
}

LAPILLI_TEST("reconcile: gh pr list の状態の写し方・argv・壊れた出力 (TS 版と同じ行)") {
	for (const auto& item : fixture().at("reconcile")) {
		const auto name = item.at("name").get<std::string>();
		const auto& env = item.at("env");
		const EnvReader reader = [&env](const char* key) -> std::optional<std::string> {
			if (const auto found = env.find(key); found != env.end()) return found->get<std::string>();
			if (std::string(key) == "CONCORDIA_PR_RECONCILE_ENABLED") return std::string("1");
			return std::nullopt;
		};
		const auto config = read_reconcile_config(reader);
		auto db = memory_db();
		for (const auto& s : item.at("seeds")) {
			auto statement = db.prepare("INSERT INTO pr_records (repo_origin, number, title, state, ci_status, review_state, author_session_id, created_at, updated_at)"
										" VALUES (?, ?, ?, ?, ?, ?, ?, 10, 10)");
			statement.bind(1, s[0].get<std::string>());
			statement.bind(2, s[1].get<std::int64_t>());
			statement.bind(3, s[2].get<std::string>());
			statement.bind(4, s[3].get<std::string>());
			statement.bind(5, s[4].get<std::string>());
			statement.bind(6, s[5].get<std::string>());
			statement.bind(7, opt_text(s[6]));
			statement.run();
		}
		PrRecordsRepository repo(std::move(db), [] { return std::int64_t{3000}; });
		Json asked = Json::array();
		const auto& lists = item.at("lists");
		const FetchPrsForOrigin fetch = [&](const std::string& origin) -> Json {
			asked.push_back(origin);
			const auto found = lists.find(origin);
			if (found == lists.end() || *found == "throw") throw std::runtime_error("gh failed");
			return *found;
		};
		const auto result = run_reconcile(repo, fetch, config, [](const std::string&) {});
		LAPILLI_CHECK(same(Json{{"scanned", result.scanned}, {"updated", result.updated}}, item.at("result"), "reconcile " + name));
		LAPILLI_CHECK(same(asked, item.at("asked"), "asked " + name));
		LAPILLI_CHECK(same(rows_of(repo), item.at("rows"), "rows " + name));
	}
	//既定の取得 (gh pr list) の argv と、配列でない・JSON でない出力
	const auto& gh_case = fixture().at("reconcile_gh");
	{
		auto db = memory_db();
		db.exec("INSERT INTO pr_records (repo_origin, number, title, state, ci_status, review_state, created_at, updated_at)"
				" VALUES ('LUDIARS/Concordia', 1, 'x', 'open', 'unknown', 'none', 10, 10), ('LUDIARS/Revisor', 2, 'y', 'open', 'unknown', 'none', 10, 10)");
		PrRecordsRepository repo(std::move(db), [] { return std::int64_t{3100}; });
		Json calls = Json::array();
		const GhRun run = [&](const std::vector<std::string>& args, std::chrono::milliseconds, std::size_t) -> std::string {
			calls.push_back(Json(args));
			if (args[3] == "LUDIARS/Concordia") {
				Json pr = Json::object();
				pr["number"] = 1;
				pr["title"] = "gh の題名";
				pr["url"] = "https://github.com/LUDIARS/Concordia/pull/1";
				pr["state"] = "OPEN";
				pr["headRefName"] = "feat/x";
				pr["headRefOid"] = "sha1";
				pr["baseRefName"] = "main";
				pr["additions"] = 1;
				pr["deletions"] = 2;
				pr["changedFiles"] = 3;
				pr["reviewDecision"] = "APPROVED";
				pr["statusCheckRollup"] = Json::array();
				pr["mergedAt"] = nullptr;
				pr["closedAt"] = nullptr;
				pr["isDraft"] = false;
				pr["isCrossRepository"] = false;
				return Json::array({pr}).dump();
			}
			return R"({"not":"array"})";
		};
		ReconcileConfig config;
		config.enabled = true;
		const auto result = run_reconcile(repo, gh_fetch_prs(run), config, [](const std::string&) {});
		LAPILLI_CHECK(same(Json{{"scanned", result.scanned}, {"updated", result.updated}}, gh_case.at("result"), "reconcile_gh"));
		LAPILLI_CHECK(same(calls, gh_case.at("calls"), "reconcile_gh calls"));
		LAPILLI_CHECK(same(rows_of(repo), gh_case.at("rows"), "reconcile_gh rows"));
	}
	{
		auto db = memory_db();
		db.exec("INSERT INTO pr_records (repo_origin, number, title, state, ci_status, review_state, created_at, updated_at)"
				" VALUES ('LUDIARS/Concordia', 1, 'x', 'open', 'unknown', 'none', 10, 10)");
		PrRecordsRepository repo(std::move(db), [] { return std::int64_t{3100}; });
		const GhRun run = [](const std::vector<std::string>&, std::chrono::milliseconds, std::size_t) { return std::string("not json"); };
		ReconcileConfig config;
		config.enabled = true;
		std::vector<std::string> warnings;
		const auto result = run_reconcile(repo, gh_fetch_prs(run), config, [&](const std::string& w) { warnings.push_back(w); });
		const auto& want = fixture().at("reconcile_gh_bad_json");
		LAPILLI_CHECK(same(Json{{"scanned", result.scanned}, {"updated", result.updated}}, want.at("result"), "bad json"));
		LAPILLI_CHECK(same(rows_of(repo), want.at("rows"), "bad json rows"));
		LAPILLI_CHECK(warnings.size() == 1u);
	}
}

LAPILLI_TEST("gh: 本物の起動 (シェルなし・同じ argv)・終了コード・時間切れ・出力の上限・見つからないとき") {
	TempDir dir;
#ifdef _WIN32
	const std::string gh = "gh.exe";
	constexpr char separator = ';';
#else
	const std::string gh = "gh";
	constexpr char separator = ':';
#endif
	const auto script = dir.path / gh;
	std::filesystem::copy_file(CONCORDIA_FAKE_GH, script);
	const char* old_path = std::getenv("PATH");
	const std::string saved = old_path ? old_path : "";
	setenv("PATH", (dir.path.string() + separator + saved).c_str(), 1);
	const auto run = gh_cli_runner();
	LAPILLI_CHECK_EQ(run({"search", "prs", "--owner", "a b", "$(x)"}, std::chrono::milliseconds(5000), 1024),
		std::string("[search][prs][--owner][a b][$(x)]"));
	const auto failure_of = [&run](const std::vector<std::string>& args, std::chrono::milliseconds timeout, std::size_t max) {
		try {
			run(args, timeout, max);
		} catch (const GhError& error) {
			return std::string(error.what());
		}
		return std::string("(no error)");
	};
	LAPILLI_CHECK_EQ(failure_of({"fail"}, std::chrono::milliseconds(5000), 1024), gh + std::string(" exited with code 3"));
	LAPILLI_CHECK_EQ(failure_of({"sleep"}, std::chrono::milliseconds(300), 1024), gh + std::string(" timed out after 300ms"));
	LAPILLI_CHECK_EQ(failure_of({std::string(100, 'x')}, std::chrono::milliseconds(5000), 10), gh + std::string(" output exceeded 10 bytes"));
	setenv("PATH", dir.path.string().c_str(), 1);
	std::filesystem::remove(script);
	LAPILLI_CHECK_EQ(failure_of({"x"}, std::chrono::milliseconds(5000), 1024), "spawn " + gh + " ENOENT");
	setenv("PATH", saved.c_str(), 1);
}

LAPILLI_TEST("revisor: 一覧の読み取り・失敗の分類・口の答えが TS 版と同じ") {
	const auto seeded = queue_repo(fixture().at("queue").at("seeds").at("seeded"), 1765681200);
	for (const auto& scenario : fixture().at("revisor")) {
		const auto name = scenario.at("name").get<std::string>();
		Json calls = Json::array();
		std::mutex calls_mutex;
		const auto& service = scenario.at("service");
		const auto& routes = scenario.at("routes");
		RevisorReaderOptions options;
		options.find = [&]() -> std::optional<excubitor::Service> {
			{
				const std::lock_guard lock(calls_mutex);
				calls.push_back(Json{{"excubitor", "revisor"}});
			}
			if (service.is_null()) return std::nullopt;
			if (service.contains("throw")) throw excubitor::ExcubitorError(service.at("throw").get<std::string>());
			return excubitor::parse_service(service);
		};
		options.fetch = [&](const ClientRequest& request) {
			Json headers = Json::object();
			for (const auto& [key, value] : request.headers) headers[key] = value;
			{
				const std::lock_guard lock(calls_mutex);
				calls.push_back(Json{{"url", request.url}, {"headers", headers}});
			}
			const auto search = request.url.substr(request.url.find('?'));
			const auto found = routes.find(search);
			if (found == routes.end() || found->contains("throw")) throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::connect, "refused");
			ClientResponse response;
			response.status = found->at("status").get<int>();
			response.body = found->at("body").get<std::string>();
			return response;
		};
		RevisorReader reader(options);
		const auto run = [](const auto& fn) {
			Json out = Json::object();
			try {
				out["result"] = fn();
			} catch (const std::exception& error) {
				out["error"] = error.what();
				const auto reason = revisor_failure_reason(error);
				out["reason"] = reason ? Json(*reason) : Json(nullptr);
				const auto* request = dynamic_cast<const RevisorRequestError*>(&error);
				out["status"] = request && request->status() ? Json(*request->status()) : Json(nullptr);
			}
			return out;
		};
		//open と要約は並んで読むので、呼ばれた順を問わずに比べる
		const auto sorted = [](const Json& list) {
			std::vector<Json> items(list.begin(), list.end());
			std::stable_sort(items.begin(), items.end(), [](const Json& a, const Json& b) { return a.dump() < b.dump(); });
			return Json(items);
		};
		LAPILLI_CHECK(same(run([&] { return local_prs_json(reader.list_local_prs()); }), scenario.at("list"), "list " + name));
		LAPILLI_CHECK(same(sorted(calls), sorted(scenario.at("list_calls")), "list calls " + name));
		calls = Json::array();
		LAPILLI_CHECK(same(run([&] { return local_prs_json(reader.list_open_local_prs()); }), scenario.at("open"), "open " + name));
		LAPILLI_CHECK(same(calls, scenario.at("open_calls"), "open calls " + name));
		LAPILLI_CHECK(same(run([&] { return Json(reader.base_url()); }), scenario.at("base_url"), "base " + name));

		http::PrRouteDeps deps;
		deps.repo = seeded.get();
		deps.revisor = reader.reader();
		LAPILLI_CHECK(route_matches(deps, "/v1/prs/revisor", scenario.at("route"), name));
		LAPILLI_CHECK(route_matches(deps, "/v1/prs/revisor/digest", scenario.at("digest_all"), name));
		LAPILLI_CHECK(route_matches(deps, "/v1/prs/revisor/digest?repository=https%3A%2F%2Fgithub.com%2Fludiars%2Fconcordia.git",
			scenario.at("digest_scoped"), name));
	}
	http::PrRouteDeps none;
	none.repo = seeded.get();
	LAPILLI_CHECK(route_matches(none, "/v1/prs/revisor", fixture().at("revisor_unconfigured").at("route"), "unconfigured"));
	LAPILLI_CHECK(route_matches(none, "/v1/prs/revisor/digest?repository=o/r", fixture().at("revisor_unconfigured").at("digest"), "unconfigured"));
}

LAPILLI_TEST("revisor: 時間切れは timeout に分ける") {
	RevisorReaderOptions options;
	excubitor::Service service;
	service.code = "revisor";
	service.port = 4300;
	options.find = [service] { return std::optional<excubitor::Service>(service); };
	options.fetch = [](const ClientRequest&) -> ClientResponse { throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::timeout, "slow"); };
	options.timeout_ms = 1234;
	RevisorReader reader(options);
	std::string reason;
	std::string message;
	try {
		reader.list_local_prs();
	} catch (const std::exception& error) {
		reason = revisor_failure_reason(error).value_or("");
		message = error.what();
	}
	LAPILLI_CHECK_EQ(reason, std::string("timeout"));
	LAPILLI_CHECK_EQ(message, std::string("Revisor local PR listing timed out after 1234ms"));
}

LAPILLI_TEST("listing: 重ね合わせ・local PR の Markdown・ダイジェスト・repository の検査") {
	for (const auto& item : fixture().at("overlay")) {
		std::optional<std::vector<LocalPr>> summaries;
		if (!item.at("summaries").is_null()) summaries = local_prs(item.at("summaries"));
		LAPILLI_CHECK(same(local_prs_json(overlay_open_details(summaries, local_prs(item.at("open")))), item.at("result"), "overlay"));
	}
	const auto& listing = fixture().at("listing");
	LAPILLI_CHECK(same_text(std::string(kRevisorPrGuidance), listing.at("guidance").get<std::string>(), "guidance"));
	for (const auto& render : listing.at("renders")) {
		LocalPrListOptions options;
		const auto& given = render.at("options");
		if (given.contains("repository")) options.repository = given.at("repository").get<std::string>();
		if (given.contains("limit")) options.limit = given.at("limit").get<double>();
		LAPILLI_CHECK(same_text(render_local_pr_list_markdown(local_prs(render.at("prs")), options), render.at("markdown").get<std::string>(),
			"listing " + given.dump()));
	}
	const auto listing_prs = local_prs(listing.at("renders")[0].at("prs"));
	for (const auto& digest : listing.at("digests")) {
		const auto reader = digest.at("reader").get<std::string>();
		std::function<std::vector<LocalPr>()> list;
		if (reader == "throws") list = []() -> std::vector<LocalPr> { throw std::runtime_error("boom"); };
		if (reader == "ok") list = [&listing_prs] { return listing_prs; };
		LocalPrListOptions options;
		if (digest.at("options").contains("repository")) options.repository = digest.at("options").at("repository").get<std::string>();
		const auto result = build_local_pr_digest(list, options);
		Json got = Json::object();
		got["markdown"] = result.markdown;
		got["openCount"] = result.open_count;
		got["error"] = result.error ? Json(*result.error) : Json(nullptr);
		LAPILLI_CHECK(same(got, digest.at("result"), "digest " + reader));
	}
	http::PrRouteDeps deps;
	const auto seeded = queue_repo(fixture().at("queue").at("seeds").at("seeded"), 1765681200);
	deps.repo = seeded.get();
	deps.revisor = RevisorLocalPrReader{[&listing_prs] { return listing_prs; }, [] { return std::string("http://127.0.0.1:4300"); }};
	for (const auto& item : fixture().at("digest_route")) {
		LAPILLI_CHECK(route_matches(deps, "/v1/prs/revisor/digest" + item.at("query").get<std::string>(), item.at("response"), "digest route"));
	}
}

LAPILLI_TEST("routes: /v1/prs・/digest・/list が TS 版と同じ本文") {
	const auto& want = fixture().at("routes");
	const auto now = want.at("now").get<std::int64_t>();
	const auto repo = queue_repo(fixture().at("queue").at("seeds").at("seeded"), now);
	http::PrRouteDeps deps;
	deps.repo = repo.get();
	deps.now_sec = [now] { return now; };
	for (const auto& item : want.at("items")) LAPILLI_CHECK(route_matches(deps, item.at("url").get<std::string>(), item.at("response"), "route"));

	//GET 以外・知らない口・DB なし
	auto post = get_request("/v1/prs/list");
	post.method = "POST";
	LAPILLI_CHECK(http::handle_prs(deps, post, http::RequestContext{})->status == 405);
	LAPILLI_CHECK(http::handle_prs(deps, get_request("/v1/prs/nope"), http::RequestContext{})->status == 404);
	LAPILLI_CHECK(!http::handle_prs(deps, get_request("/v1/prsx"), http::RequestContext{}));
	LAPILLI_CHECK(!http::handle_prs(deps, get_request("/v1/projects"), http::RequestContext{}));
	const http::PrRouteDeps no_db;
	LAPILLI_CHECK(http::handle_prs(no_db, get_request("/v1/prs"), http::RequestContext{})->status == 503);
	LAPILLI_CHECK(http::pr_route_needs_lane(get_request("/v1/prs/revisor")));
	LAPILLI_CHECK(http::pr_route_needs_lane(get_request("/v1/prs/revisor/digest")));
	LAPILLI_CHECK(!http::pr_route_needs_lane(get_request("/v1/prs")));
}

LAPILLI_TEST("revisor config: workflow token の状態と取り出し (暗号化・平文・鍵違い・壊れた値)") {
	const auto& want = fixture().at("revisor_config");
	const auto key = shared::resolve_secret_key(want.at("key_env").get<std::string>(), "/nonexistent");
	LAPILLI_CHECK(key.has_value());
	const shared::SecretBox box(*key);
	for (const auto& item : want.at("items")) {
		const auto name = item.at("name").get<std::string>();
		const auto stored = opt_text(item.at("stored"));
		const auto resolution = resolve_revisor_workflow_token(stored, &box);
		LAPILLI_CHECK(same_text(resolution.token, item.at("token").get<std::string>(), "token " + name));
		LAPILLI_CHECK(same(revisor_config_status_json(resolution), item.at("status"), "status " + name));
		auto db = memory_db();
		if (stored) {
			auto statement = db.prepare("INSERT INTO revisor_config (key, value) VALUES ('workflow_token_enc', ?)");
			statement.bind_all(*stored);
			statement.run();
		}
		RevisorConfigRepository config(std::move(db));
		http::PrRouteDeps deps;
		deps.revisor_config = &config;
		deps.secret_box = &box;
		LAPILLI_CHECK(route_matches(deps, "/v1/admin/revisor/config", item.at("route"), "config " + name));
	}
	//鍵が無いのに暗号化した値がある: 未設定と答えず 503 (C++ 版は鍵を作らない)
	auto db = memory_db();
	db.exec("INSERT INTO revisor_config (key, value) VALUES ('workflow_token_enc', 'enc:v1:48z2pKRZzX6iYkM8:oHTfMj2ZJV7tTC726L93zg==:m1dNSBI0s0b8ofnONpU6+6u+')");
	RevisorConfigRepository config(std::move(db));
	http::PrRouteDeps deps;
	deps.revisor_config = &config;
	const auto response = http::handle_prs(deps, get_request("/v1/admin/revisor/config"), http::RequestContext{});
	LAPILLI_CHECK(response->status == 503);
	LAPILLI_CHECK(response->body.find("workflow-token") == std::string::npos);
	//平文は鍵なしでも読める
	LAPILLI_CHECK(resolve_revisor_workflow_token(std::string(" plain "), nullptr).token == "plain");
	auto put = get_request("/v1/admin/revisor/config");
	put.method = "PUT";
	LAPILLI_CHECK(http::handle_prs(deps, put, http::RequestContext{})->status == 405);
}

LAPILLI_TEST("endpoint: Revisor の /health の確かめと、届かないときの文") {
	const auto& want = fixture().at("endpoint");
	for (const auto& item : want.at("health")) LAPILLI_CHECK(is_revisor_health(item.at("body")) == item.at("result").get<bool>());
	const std::map<std::string, std::pair<std::string, std::size_t>> cases{
		{"excubitor_throws", {"Excubitor lookup failed", 1}},
		{"no_port", {"Excubitor has no valid port for revisor", 0}},
		{"no_port_with_declared", {"Excubitor has no valid port for revisor", 1}},
	};
	for (const auto& item : want.at("unresolved")) {
		const auto& [state, count] = cases.at(item.at("name").get<std::string>());
		LAPILLI_CHECK(same_text(revisor_endpoint_unresolved_message(state, count), item.at("error").get<std::string>(), "unresolved"));
	}
}

LAPILLI_TEST("commands: Discord の /prs・/rv-prs と Slack の /concordia prs が TS 版と同じ文") {
	const auto& want = fixture().at("commands");
	const auto now = want.at("now").get<std::int64_t>();
	const auto& seeds = fixture().at("queue").at("seeds");
	std::map<std::string, std::unique_ptr<PrRecordsRepository>> repos;
	repos["seeded"] = queue_repo(seeds.at("seeded"), now);
	repos["empty"] = queue_repo(seeds.at("empty"), now);
	for (const auto& item : want.at("prs")) {
		if (item.at("name") == "long") repos["long"] = queue_repo(item.at("seeds"), now);
	}
	for (const auto& item : want.at("prs")) {
		const auto name = item.at("name").get<std::string>();
		http::PrRouteDeps deps;
		deps.repo = repos.at(name).get();
		deps.now_sec = [now] { return now; };
		const auto command = notify::prs_command(local_get(deps));
		LAPILLI_CHECK(command.defer);
		const auto reply = command.run(notify::InteractionContext{});
		LAPILLI_CHECK(reply.ephemeral);
		LAPILLI_CHECK(same_text(reply.content, item.at("reply").at("content").get<std::string>(), "/prs " + name));
	}
	for (const auto& item : want.at("slack")) {
		const auto name = item.at("name").get<std::string>();
		http::PrRouteDeps deps;
		deps.now_sec = [now] { return now; };
		TempDir dir;
		std::unique_ptr<PrRecordsRepository> failing;
		if (name == "failing") {
			//表を消した DB (読み取りが失敗する)
			const auto path = (dir.path / "f.db").string();
			auto db = Database::open(path, create_options());
			ensure_pr_schema(db);
			failing = std::make_unique<PrRecordsRepository>(std::move(db));
			Database::open(path, create_options()).exec("DROP TABLE pr_records");
			deps.repo = failing.get();
		} else {
			deps.repo = repos.at(name == "pr_alias" ? std::string("long") : name).get();
		}
		LAPILLI_CHECK(same_text(slack_prs_reply(local_get(deps)), item.at("reply").get<std::string>(), "slack " + name));
	}
	const auto listing_prs = local_prs(fixture().at("listing").at("renders")[0].at("prs"));
	const auto seeded = queue_repo(seeds.at("seeded"), now);
	for (const auto& item : want.at("rv_prs")) {
		const auto name = item.at("name").get<std::string>();
		http::PrRouteDeps deps;
		deps.repo = seeded.get();
		std::vector<LocalPr> rows = listing_prs;
		if (name == "long") rows = local_prs(item.at("prs"));
		if (name == "down") {
			deps.revisor = RevisorLocalPrReader{[]() -> std::vector<LocalPr> { throw std::runtime_error("ECONNREFUSED 127.0.0.1:4300"); },
				[] { return std::string("x"); }};
		} else if (name != "unconfigured") {
			deps.revisor = RevisorLocalPrReader{[rows] { return rows; }, [] { return std::string("x"); }};
		}
		const auto command = notify::rv_prs_command(local_get(deps));
		LAPILLI_CHECK(command.defer);
		notify::InteractionContext context;
		if (item.at("options").contains("repository")) {
			context.options = Json::array({Json{{"type", 3}, {"name", "repository"}, {"value", item.at("options").at("repository")}}});
		}
		const auto reply = command.run(context);
		LAPILLI_CHECK(same_text(reply.content, item.at("reply").at("content").get<std::string>(), "/rv-prs " + name));
	}
	//名前と説明 (TS 版の setName / setDescription / setRequired の並び)
	const auto builder = [](const notify::SlashCommand& command) {
		Json out = Json::array();
		out.push_back(Json::array({"setName", command.name}));
		out.push_back(Json::array({"setDescription", command.description}));
		for (const auto& option : command.options) {
			out.push_back(Json::array({"setName", option.at("name")}));
			out.push_back(Json::array({"setDescription", option.at("description")}));
			out.push_back(Json::array({"setRequired", option.at("required")}));
		}
		return out;
	};
	LAPILLI_CHECK(same(builder(notify::prs_command({})), want.at("definitions").at("prs"), "definition prs"));
	LAPILLI_CHECK(same(builder(notify::rv_prs_command({})), want.at("definitions").at("rv_prs"), "definition rv-prs"));
	LAPILLI_CHECK(notify::rv_prs_command({}).options[0].at("type") == 3);

	//口が答えないとき (失敗の文)
	const LocalGet broken = [](const std::string&, const std::string&) -> LocalResponse { throw std::runtime_error("down"); };
	LAPILLI_CHECK_EQ(prs_command_reply(broken), std::string("pr queue failed: down"));
	LAPILLI_CHECK_EQ(rv_prs_command_reply(broken, ""), std::string(kRvPrsFailed));
	LAPILLI_CHECK_EQ(slack_prs_reply(broken), std::string("エラー: down"));
	const LocalGet unavailable = [](const std::string&, const std::string&) { return LocalResponse{503, R"({"error":"pr_records_unavailable"})"}; };
	LAPILLI_CHECK_EQ(prs_command_reply(unavailable), std::string("pr queue failed: pr_records_unavailable"));
	LAPILLI_CHECK_EQ(slack_prs_reply(unavailable), std::string("PR キュー取得失敗 (503)"));
	const LocalGet blank = [](const std::string&, const std::string&) { return LocalResponse{200, R"({"markdown":"  "})"}; };
	LAPILLI_CHECK_EQ(slack_prs_reply(blank), std::string("PR はありません。"));
	LAPILLI_CHECK_EQ(prs_command_reply(blank), std::string("  "));
	const LocalGet empty_md = [](const std::string&, const std::string&) { return LocalResponse{200, R"({"markdown":""})"}; };
	LAPILLI_CHECK_EQ(rv_prs_command_reply(empty_md, ""), std::string("(empty)"));
	const LocalGet no_md = [](const std::string&, const std::string&) { return LocalResponse{200, "{}"}; };
	LAPILLI_CHECK_EQ(prs_command_reply(no_md), std::string("(empty)"));
}

LAPILLI_TEST("shared read cache: 同じキーは TTL の間 1 回だけ読み、失敗は覚えない") {
	std::int64_t now = 0;
	SharedReadCache<int> cache(1000, [&now] { return now; });
	int loads = 0;
	LAPILLI_CHECK(cache.get("k", [&] { return ++loads; }) == 1);
	LAPILLI_CHECK(cache.get("k", [&] { return ++loads; }) == 1);
	now = 1500;
	LAPILLI_CHECK(cache.get("k", [&] { return ++loads; }) == 2);
	cache.invalidate("k");
	LAPILLI_CHECK(cache.get("k", [&] { return ++loads; }) == 3);
	LAPILLI_CHECK_THROWS(cache.get("e", []() -> int { throw std::runtime_error("x"); }));
	LAPILLI_CHECK(cache.get("e", [] { return 7; }) == 7);
	cache.invalidate();
	LAPILLI_CHECK(cache.get("k", [&] { return ++loads; }) == 4);
}

LAPILLI_TEST("periodic: 初回の遅れと trigger") {
	std::atomic<int> runs{0};
	shared::Periodic periodic("t", std::chrono::hours(1), std::chrono::milliseconds(50), [&] { ++runs; }, [](const std::string&) {});
	periodic.start();
	std::this_thread::sleep_for(std::chrono::milliseconds(20));
	LAPILLI_CHECK(runs.load() == 0);
	for (int i = 0; i < 100 && runs.load() == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
	LAPILLI_CHECK(runs.load() == 1);
	periodic.trigger();
	for (int i = 0; i < 100 && runs.load() == 1; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
	LAPILLI_CHECK(runs.load() == 2);
	periodic.stop();
	//初回の遅れの間の trigger はすぐ回す
	std::atomic<int> early{0};
	shared::Periodic waiting("t2", std::chrono::hours(1), std::chrono::hours(1), [&] { ++early; }, [](const std::string&) {});
	waiting.start();
	waiting.trigger();
	for (int i = 0; i < 100 && early.load() == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
	LAPILLI_CHECK(early.load() == 1);
	waiting.stop();
}

LAPILLI_TEST("同期: base が develop の merged を見るたびに確認待ちの受け口へ渡す (P7f。C++ 版で足した見張り)") {
	const auto& item = fixture().at("reconcile")[0];
	auto db = memory_db();
	db.exec("INSERT INTO pr_records (repo_origin, number, title, state, ci_status, review_state, created_at, updated_at)"
			" VALUES ('LUDIARS/Concordia', 9, 'develop', 'open', 'unknown', 'none', 10, 10)");
	PrRecordsRepository repo(std::move(db), [] { return std::int64_t{3000}; });
	ReconcileConfig config;
	config.enabled = true;
	const FetchPrsForOrigin fetch = [&](const std::string& origin) -> Json { return item.at("lists").at(origin); };
	std::vector<DevelopMerge> merges;
	std::vector<std::string> warnings;
	const auto warn = [&](const std::string& w) { warnings.push_back(w); };
	run_reconcile(repo, fetch, config, warn, {}, [&](const DevelopMerge& merge) { merges.push_back(merge); });
	LAPILLI_CHECK_EQ(merges.size(), 1u);
	LAPILLI_CHECK_EQ(merges[0].repo_origin, std::string("LUDIARS/Concordia"));
	LAPILLI_CHECK_EQ(merges[0].number, 9);
	LAPILLI_CHECK_EQ(merges[0].title, std::string("t"));
	LAPILLI_CHECK(merges[0].url == std::optional<std::string>("https://github.com/LUDIARS/Concordia/pull/1"));
	//merged になった後も毎回渡す (受け手が冪等)。受け手の失敗は warn だけで続ける
	auto db2 = memory_db();
	db2.exec("INSERT INTO pr_records (repo_origin, number, title, state, ci_status, review_state, created_at, updated_at)"
			 " VALUES ('LUDIARS/Concordia', 9, 'develop', 'open', 'unknown', 'none', 10, 10)");
	PrRecordsRepository repo2(std::move(db2), [] { return std::int64_t{3000}; });
	run_reconcile(repo2, fetch, config, warn, {}, [](const DevelopMerge&) { throw std::runtime_error("intake down"); });
	bool warned = false;
	for (const auto& w : warnings) warned = warned || w == "develop merge intake failed: intake down";
	LAPILLI_CHECK(warned);
}
