// Domain: chat-platforms
// P7j: 審査レポート。語・時刻・分割・記録の読み方・文書と投稿・受領の照合・受領の台帳・スレッドへの配送。
// 期待値は TS 版 (src/discord/test-forum-report*.ts・src/db/discord-review-report-receipts-repo.ts) を
// native/parity/tools/review_report.mjs で動かして書き出したもの (native/parity/fixtures/review_report.json)。
// 偽のスレッド (投稿の一覧・添付・送信) はその道具と同じ振る舞いにしてある (一覧は ID で束ねる discord.js の Collection と同じ)。
#include "notify/review_report.hpp"
#include "notify/review_report_receipts.hpp"
#include "notify/review_report_text.hpp"
#include "notify/review_report_thread.hpp"
#include "notify/test_forum.hpp"
#include "notify/discord_interactions.hpp"
#include "notify/test_forum_controls.hpp"
#include "notify/test_forum_interaction.hpp"
#include "notify/test_forum_merge.hpp"
#include "notify/test_surfaces.hpp"
#include "pr/revisor_write.hpp"
#include "pr/test_workflow.hpp"
#include "support/test_paths.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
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

constexpr std::int64_t kT0 = 1800000000000;

const Json& fixture() {
	static const Json loaded = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/review_report.json", std::ios::binary);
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
	std::cerr << "mismatch " << what << "\n  actual:   " << a.dump().substr(0, 4000) << "\n  expected: " << e.dump().substr(0, 4000) << "\n";
	return false;
}

Json opt_text(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

struct TempDb {
	std::string dir;
	std::string path;
	TempDb() {
		char pattern[] = "/tmp/concordia-p7j-report-XXXXXX";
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

const std::set<std::string> kIntegerColumns = {"attempted_at", "legacy_receipts_imported_at", "cid", "notnull", "pk", "id", "pr_number", "hashed"};

Json query_rows(Database& db, const std::string& sql) {
	Json rows = Json::array();
	auto s = db.prepare(sql);
	s.for_each([&rows](const lapilli::sqlite::Statement& row) {
		Json item = Json::object();
		for (int i = 0; i < row.column_count(); ++i) {
			const auto name = row.column_name(i);
			if (row.column_is_null(i)) item[name] = nullptr;
			else if (kIntegerColumns.contains(name)) item[name] = row.column_int64(i);
			else item[name] = row.column_text(i);
		}
		rows.push_back(std::move(item));
	});
	return rows;
}

Json document_json(const ReviewDocument& d) {
	return Json{{"key", d.key}, {"legacyMessageKeys", d.legacy_message_keys}, {"title", d.title}, {"text", d.text}, {"fileStem", d.file_stem}};
}

Json message_json(const ReviewReportMessage& m) {
	Json out{{"key", m.key}, {"legacyKeys", m.legacy_keys}, {"content", m.content}};
	if (m.attachment) out["attachment"] = Json{{"name", m.attachment->name}, {"text", m.attachment->text}};
	return out;
}

ReviewReportMessage message_of(const Json& value) {
	ReviewReportMessage m;
	m.key = value.at("key").get<std::string>();
	m.legacy_keys = value.at("legacyKeys").get<std::vector<std::string>>();
	m.content = value.at("content").get<std::string>();
	if (value.contains("attachment")) m.attachment = ReportAttachment{value["attachment"]["name"], value["attachment"]["text"]};
	return m;
}

std::vector<ReportReceipt> receipts_of(const Json& value) {
	std::vector<ReportReceipt> out;
	for (const auto& r : value) {
		out.push_back(ReportReceipt{r["key"], r["state"], r["messageId"].is_null() ? std::nullopt : std::optional<std::string>(r["messageId"].get<std::string>()),
			r["attemptedAtMs"].get<std::int64_t>()});
	}
	return out;
}

Json receipt_json(const ReportReceipt& r) {
	return Json{{"report_key", r.key}, {"state", r.state}, {"message_id", opt_text(r.message_id)}, {"attempted_at", r.attempted_at_ms}};
}

} // namespace

LAPILLI_TEST("受領の表の形は TS 版の移行 107 と同じ") {
	TempDb temp;
	auto db = temp.open();
	ensure_review_report_schema(db);
	ensure_review_report_schema(db);
	for (const auto* table : {"discord_review_report_receipts", "discord_review_report_threads"}) {
		const auto expected = fixture()["schema"][table];
		const auto sql = query_rows(db, std::string("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = '") + table + "'");
		LAPILLI_CHECK(same(sql.at(0)["sql"], expected["sql"], table));
		const auto columns = query_rows(db, std::string("SELECT cid, name, type, \"notnull\", dflt_value, pk FROM pragma_table_info('") + table + "')");
		LAPILLI_CHECK(same(columns, expected["columns"], std::string(table) + " columns"));
	}
	db.exec("CREATE TABLE IF NOT EXISTS x (a)");
	TempDb broken;
	auto other = broken.open();
	other.exec("CREATE TABLE discord_review_report_receipts (scope TEXT, thread_id TEXT)");
	LAPILLI_CHECK_THROWS(ensure_review_report_schema(other));
}

LAPILLI_TEST("語・時刻・所要・分割は TS 版と同じ") {
	const auto& labels = fixture()["labels"];
	for (const auto& c : labels["result"]) LAPILLI_CHECK_EQ(check_result_label(c["s"]), c["label"].get<std::string>());
	for (const auto& c : labels["entry"]) LAPILLI_CHECK_EQ(report_entry_status_label(c["s"]), c["label"].get<std::string>());
	for (const auto& c : labels["stage"]) LAPILLI_CHECK_EQ(review_stage_label(c["s"]), c["label"].get<std::string>());
	for (const auto& c : labels["security"]) LAPILLI_CHECK_EQ(security_status_label(c["s"]), c["label"].get<std::string>());
	for (const auto& c : labels["time"]) LAPILLI_CHECK(same(Json(format_report_time(c["s"].get<std::string>())), c["text"], c["s"].get<std::string>()));
	for (const auto& c : labels["duration"]) {
		const auto ms = c["ms"].is_null() ? std::nullopt : std::optional<double>(c["ms"].get<double>());
		const auto text = format_duration(ms);
		LAPILLI_CHECK(same(text ? Json(*text) : Json(nullptr), c["text"], "duration"));
	}
	for (const auto& c : fixture()["split"]) {
		Json actual = Json::object();
		try {
			actual["parts"] = split_review_text(c["text"].get<std::string>(), c["limit"].get<std::size_t>());
		} catch (const std::exception& error) {
			actual["error"] = error.what();
		}
		Json expected = c;
		expected.erase("text");
		expected.erase("limit");
		LAPILLI_CHECK(same(actual, expected, "split " + c["text"].get<std::string>()));
	}
}

LAPILLI_TEST("記録の読み方と伏せた行の置き換えは TS 版と同じ") {
	for (const auto& c : fixture()["content"]) {
		const auto read = read_entry_content(c["content"].get<std::string>());
		Json actual = Json::object();
		switch (read.kind) {
		case EntryContentKind::structured:
			actual = Json{{"kind", "structured"}, {"value", read.value}};
			break;
		case EntryContentKind::masked:
			actual = Json{{"kind", "masked"}, {"rules", read.rules}};
			break;
		case EntryContentKind::text:
			actual = Json{{"kind", "text"}, {"text", read.text}};
			break;
		case EntryContentKind::unreadable:
			actual = Json{{"kind", "unreadable"}};
			break;
		}
		LAPILLI_CHECK(same(actual, c["read"], c["content"].get<std::string>()));
	}
	for (const auto& c : fixture()["humanize"]) LAPILLI_CHECK_EQ(humanize_masked_lines(c["text"].get<std::string>()), c["out"].get<std::string>());
}

LAPILLI_TEST("文書と投稿への分け方は TS 版と同じ (鍵・旧受領印の鍵・本文・添付)") {
	const auto& source = fixture()["document_source"];
	const auto candidates = build_test_forum_candidates(pr::parse_open_local_prs(Json{{"pullRequests", source["pullRequests"]}}, source["repositories"]));
	const auto& expected = fixture()["documents"];
	LAPILLI_CHECK_EQ(candidates.size(), expected.size());
	for (std::size_t i = 0; i < std::min(candidates.size(), expected.size()); ++i) {
		const auto documents = review_documents(candidates[i]);
		Json docs = Json::array();
		for (const auto& d : documents) docs.push_back(document_json(d));
		const auto& want = expected[i]["documents"];
		LAPILLI_CHECK_EQ(docs.size(), want.size());
		for (std::size_t k = 0; k < std::min(docs.size(), want.size()); ++k) {
			LAPILLI_CHECK(same(docs[k], want[k], "document " + std::to_string(i) + "/" + std::to_string(k) + " " + want[k]["title"].get<std::string>()));
		}
		Json messages = Json::array();
		for (const auto& m : report_messages(documents)) messages.push_back(message_json(m));
		LAPILLI_CHECK(same(messages, expected[i]["messages"], "messages " + std::to_string(i)));
	}
}

LAPILLI_TEST("受領の照合は TS 版と同じ (履歴の範囲・旧受領印の取り込み・pending の照合)") {
	for (const auto& c : fixture()["receipt_window"]) {
		const auto window = receipt_history_window(receipts_of(c["receipts"]), c["legacyImported"].get<bool>());
		LAPILLI_CHECK(same(window ? Json{{"notBeforeMs", *window}} : Json(nullptr), c["window"], "window"));
	}
	std::vector<ReviewReportMessage> messages;
	for (const auto& m : fixture()["settle_messages"]) messages.push_back(message_of(m));
	for (const auto& scenario : fixture()["settle"]) {
		Json log = Json::array();
		ThreadReceiptLedger ledger;
		ledger.import_legacy = [&log](const std::vector<std::string>& keys) { log.push_back(Json::array({"importLegacy", keys})); };
		ledger.mark_pending = [&log](const std::string& key, std::int64_t at) { log.push_back(Json::array({"markPending", key, at})); };
		ledger.mark_delivered = [&log](const std::string& key, const std::optional<std::string>& id) { log.push_back(Json::array({"markDelivered", key, opt_text(id)})); };
		ledger.forget = [&log](const std::string& key) { log.push_back(Json::array({"forget", key})); };
		std::optional<std::vector<ThreadReportPost>> history;
		if (!scenario["history"].is_null()) {
			history.emplace();
			for (const auto& p : scenario["history"]) {
				ThreadReportPost post{p["id"], p["createdAtMs"].get<std::int64_t>(), p["content"], {}, std::nullopt};
				if (!p["legacyReceiptKey"].is_null()) post.legacy_receipt_key = p["legacyReceiptKey"].get<std::string>();
				for (const auto& a : p["attachments"]) {
					const bool fail = a.value("fail", false);
					const auto text = a["text"].get<std::string>();
					post.attachments.push_back(ThreadReportAttachment{a["name"], a["size"].get<std::int64_t>(), [fail, text]() -> std::string {
						if (fail) throw std::runtime_error("read failed");
						return text;
					}});
				}
				history->push_back(std::move(post));
			}
		}
		Json actual = Json::object();
		try {
			const auto delivered = settle_receipts(messages, receipts_of(scenario["receipts"]), scenario["legacyImported"].get<bool>(), history, ledger);
			actual["delivered"] = Json(std::vector<std::string>(delivered.begin(), delivered.end()));
		} catch (const std::exception& error) {
			actual["error"] = error.what();
		}
		actual["ledger"] = log;
		Json expected = Json::object();
		expected["ledger"] = scenario["ledger"];
		if (scenario.contains("delivered")) expected["delivered"] = scenario["delivered"];
		if (scenario.contains("error")) expected["error"] = scenario["error"];
		LAPILLI_CHECK(same(actual, expected, "settle " + scenario["name"].get<std::string>()));
	}
}

LAPILLI_TEST("受領の台帳は TS 版と同じ行を書く") {
	TempDb temp;
	auto db = temp.open();
	ensure_review_report_schema(db);
	std::int64_t now = kT0;
	ReviewReportReceiptRepository repo(temp.open(), "", [&now] { return now; });
	Json steps = Json::array();
	const auto list_json = [&repo](const std::string& thread) {
		Json out = Json::array();
		for (const auto& r : repo.list(thread)) out.push_back(receipt_json(r));
		return out;
	};
	const auto step = [&steps](const char* op, Json value) { steps.push_back(Json{{"op", op}, {"value", std::move(value)}}); };
	step("list-empty", list_json("t1"));
	step("imported-empty", repo.has_imported_legacy_receipts("t1"));
	repo.import_legacy_receipts("t1", {"a", "b"});
	step("import", nullptr);
	step("imported", repo.has_imported_legacy_receipts("t1"));
	repo.import_legacy_receipts("t1", {"c"});
	step("import-again", nullptr);
	now += 5;
	repo.mark_pending("t1", "c", kT0 + 1);
	step("pending-c", nullptr);
	repo.mark_pending("t1", "a", kT0 + 2);
	step("pending-a", nullptr);
	repo.mark_pending("t1", "c", kT0 + 3);
	step("pending-c-again", nullptr);
	repo.mark_delivered("t1", "c", std::string("m-c"));
	step("delivered-c", nullptr);
	repo.mark_delivered("t1", "a", std::nullopt);
	step("delivered-a-null", nullptr);
	repo.mark_pending("t1", "d", kT0 + 4);
	step("pending-d", nullptr);
	repo.forget_pending("t1", "d");
	step("forget-d", nullptr);
	repo.forget_pending("t1", "c");
	step("forget-c", nullptr);
	repo.mark_pending("t2", "x", kT0 + 9);
	step("pending-other-thread", nullptr);
	step("list-t1", list_json("t1"));
	step("list-t2", list_json("t2"));
	const auto& expected = fixture()["receipt_repo"];
	LAPILLI_CHECK(same(steps, expected["steps"], "steps"));
	LAPILLI_CHECK(same(query_rows(db, "SELECT * FROM discord_review_report_receipts ORDER BY thread_id, report_key"), expected["rows"], "rows"));
	LAPILLI_CHECK(same(query_rows(db, "SELECT * FROM discord_review_report_threads ORDER BY thread_id"), expected["threads"], "threads"));
}

LAPILLI_TEST("スレッドへの配送は TS 版と同じ (履歴の読み方・nonce・添付・台帳)") {
	const std::vector<ReviewDocument> small = {
		{"doc-a", {"L-a"}, "PR 本文", "短い本文", "pr-body"},
		{"doc-b", {}, "長い\n記録", [] {
			 std::string text;
			 for (int i = 0; i < 1600; ++i) text += "あ";
			 return text;
		 }(),
			"review-big"},
	};
	Json small_messages = Json::array();
	for (const auto& m : report_messages(small)) small_messages.push_back(message_json(m));
	LAPILLI_CHECK(same(small_messages, fixture()["deliver_messages"], "deliver messages"));
	for (const auto& scenario : fixture()["deliver"]) {
		const auto name = scenario["name"].get<std::string>();
		TempDb temp;
		auto db = temp.open();
		ensure_review_report_schema(db);
		ReviewReportReceiptRepository repo(temp.open(), "", [] { return kT0 + 100; });
		if (scenario["imported"].get<bool>()) repo.import_legacy_receipts("777", {});
		for (const auto& seed : scenario["seed"]) {
			auto s = db.prepare("INSERT INTO discord_review_report_receipts (scope, thread_id, report_key, state, message_id, attempted_at) VALUES ('', '777', ?, ?, ?, ?)");
			s.bind_text(1, seed[0].get<std::string>());
			s.bind_text(2, seed[1].get<std::string>());
			if (seed[2].is_null()) s.bind_null(3);
			else s.bind_text(3, seed[2].get<std::string>());
			s.bind_int64(4, seed.size() > 3 ? seed[3].get<std::int64_t>() : kT0);
			s.run();
		}
		auto docs = small;
		if (scenario["legacyFooter"].get<bool>()) docs[0].legacy_message_keys = {std::string(64, 'f')};
		const auto bot = scenario["botId"].is_null() ? std::nullopt : std::optional<std::string>(scenario["botId"].get<std::string>());
		std::deque<Json> pages(scenario["pages"].begin(), scenario["pages"].end());
		std::map<std::string, std::string> attachments;
		Json log = Json::array();
		int next_id = 5000;
		ReportThreadPort port;
		port.bot_id = [bot] { return bot; };
		port.fetch_page = [&](const std::optional<std::string>& before) {
			Json options{{"limit", 100}};
			if (before) options["before"] = *before;
			log.push_back(Json::array({"messages.fetch", options}));
			std::vector<ReportThreadMessage> page;
			if (pages.empty()) return page;
			const auto raw = pages.front();
			pages.pop_front();
			for (const auto& m : raw) {
				ReportThreadMessage message;
				message.id = m["id"];
				message.created_at_ms = m["at"].get<std::int64_t>();
				message.content = m.value("content", "");
				message.author_id = m.contains("author") ? m["author"].get<std::string>() : bot.value_or("");
				if (m.contains("attachments")) {
					std::size_t index = 0;
					for (const auto& a : m["attachments"]) {
						const auto url = "https://cdn.example/" + message.id + "/" + std::to_string(index++);
						const auto text = a["text"].get<std::string>();
						attachments[url] = text;
						message.attachments.push_back(ReportThreadAttachment{a["name"], a.contains("size") ? a["size"].get<std::int64_t>() : static_cast<std::int64_t>(text.size()), url});
					}
				}
				if (m.contains("footers")) message.footers = m["footers"].get<std::vector<std::string>>();
				//discord.js の Collection は ID で束ねる (同じ ID は最初の位置に後の値)
				const auto existing = std::find_if(page.begin(), page.end(), [&message](const ReportThreadMessage& p) { return p.id == message.id; });
				if (existing != page.end()) *existing = std::move(message);
				else page.push_back(std::move(message));
			}
			return page;
		};
		port.read_attachment = [&attachments](const std::string& url) {
			const auto found = attachments.find(url);
			if (found == attachments.end()) throw std::runtime_error("Discord report attachment could not be read (404)");
			return found->second;
		};
		const bool send_fails = scenario["sendFails"].get<bool>();
		port.send = [&](const ReviewReportMessage& message, const std::string& nonce) {
			if (send_fails) throw std::runtime_error("send failed");
			const auto id = std::to_string(next_id++);
			Json files = Json::array();
			if (message.attachment) files.push_back(Json{{"name", message.attachment->name}, {"text", message.attachment->text}});
			log.push_back(Json::array({"send", Json{{"content", message.content}, {"allowedMentions", Json{{"parse", Json::array()}}}, {"nonce", nonce},
												   {"enforceNonce", true}, {"files", files}, {"id", id}}}));
			return id;
		};
		Json actual = Json::object();
		try {
			post_review_documents(port, repo.ledger("777"), docs, [] { return kT0 + 50; });
			actual["ok"] = true;
		} catch (const std::exception& error) {
			actual["error"] = error.what();
		}
		actual["log"] = log;
		actual["rows"] = query_rows(db, "SELECT report_key, state, message_id, attempted_at FROM discord_review_report_receipts ORDER BY report_key");
		actual["threads"] = query_rows(db, "SELECT thread_id, legacy_receipts_imported_at FROM discord_review_report_threads");
		Json expected = Json::object();
		for (const char* key : {"log", "rows", "threads"}) expected[key] = scenario[key];
		if (scenario.contains("ok")) expected["ok"] = scenario["ok"];
		if (scenario.contains("error")) expected["error"] = scenario["error"];
		LAPILLI_CHECK(same(actual, expected, "deliver " + name));
	}
}

namespace {

const char* view_token(MergeView view) {
	switch (view) {
	case MergeView::controls:
		return "controls";
	case MergeView::clear:
		return "clear";
	case MergeView::merge_button:
		return "merge_button";
	}
	return "other";
}

std::int64_t seed_surface(Database& db, const Json& over) {
	Json row{{"status", "open"}, {"run_state", "candidate"}, {"controls_message_id", "600"}, {"check_status", "test_ok"}, {"session_id", nullptr},
		{"local_pr_id", nullptr}};
	for (const auto& [key, value] : over.items()) {
		if (key != "pr_number") row[key] = value;
	}
	auto s = db.prepare(
		"INSERT INTO discord_test_surfaces (scope, repo_origin, pr_number, head_sha, thread_id, status, created_at, run_state, controls_message_id, "
		"check_status, session_id, local_pr_id) VALUES ('', 'LUDIARS/Concordia', ?, ?, '777', ?, 1, ?, ?, ?, ?, ?)");
	s.bind_int64(1, over.contains("pr_number") ? over["pr_number"].get<std::int64_t>() : 42);
	s.bind_text(2, std::string(40, 'a'));
	int index = 3;
	for (const char* key : {"status", "run_state", "controls_message_id", "check_status", "session_id", "local_pr_id"}) {
		if (row[key].is_null()) s.bind_null(index++);
		else s.bind_text(index++, row[key].get<std::string>());
	}
	s.run();
	return db.last_insert_rowid();
}

std::unique_ptr<std::exception> merge_error_of(const Json& spec) {
	if (spec.is_null()) return nullptr;
	if (spec["kind"] == "plain") return std::make_unique<std::runtime_error>("boom");
	return std::make_unique<pr::RevisorMergeError>("merge failed", spec["status"].is_null() ? std::nullopt : std::optional<int>(spec["status"].get<int>()),
		spec["revisorError"].is_null() ? std::nullopt : std::optional<std::string>(spec["revisorError"].get<std::string>()), spec["timedOut"].get<bool>());
}

} // namespace

LAPILLI_TEST("操作の ID の読み方・マージの文面は TS 版と同じ") {
	for (const auto& c : fixture()["control_ids"]) {
		const auto parsed = parse_test_control_id(c["id"].get<std::string>());
		const Json actual = parsed ? Json{{"action", parsed->action}, {"surfaceId", parsed->surface_id}} : Json(nullptr);
		LAPILLI_CHECK(same(actual, c["parsed"], c["id"].get<std::string>()));
	}
	const auto& m = fixture()["merge_messages"];
	LAPILLI_CHECK_EQ(std::string(kMergeAcceptedReply), m["accepted"].get<std::string>());
	LAPILLI_CHECK_EQ(std::string(kMergeInProgressReply), m["inProgress"].get<std::string>());
	for (const auto& c : m["unknownDetail"]) LAPILLI_CHECK_EQ(merge_unknown_detail(c["r"].get<std::string>()), c["text"].get<std::string>());
	for (const auto& c : m["succeeded"]) LAPILLI_CHECK_EQ(merge_succeeded_notice(42, "111", c["how"].get<std::string>()), c["text"].get<std::string>());
	LAPILLI_CHECK_EQ(merge_failed_notice(42, "111", "理由の文"), m["failed"].get<std::string>());
	LAPILLI_CHECK_EQ(merge_unknown_notice(42, "111", "理由の文"), m["unknown"].get<std::string>());
	LAPILLI_CHECK_EQ(build_test_control_id("merge", 12), std::string("test:merge:12"));
}

LAPILLI_TEST("マージのボタンは TS 版と同じ順で受付・Revisor・知らせを呼ぶ (二度押しでも要求は 1 回)") {
	for (const auto& scenario : fixture()["merge"]) {
		const auto name = scenario["name"].get<std::string>();
		TempDb temp;
		auto db = temp.open();
		ensure_test_surface_schema(db);
		TestSurfaceRepository surfaces(temp.open(), "", [] { return std::int64_t{1000}; });
		const auto id = seed_surface(db, scenario["seed"]);
		std::optional<TestSurfaceRow> surface = surfaces.find_open(id);
		Json log = Json::array();
		std::vector<MergeTargetPr> prs;
		for (const auto& p : scenario["prs"]) prs.push_back(MergeTargetPr{p["id"], p["repository"], p["number"].get<double>(), p["status"]});
		bool merged = false;
		const auto error = merge_error_of(scenario["mergeFails"]);
		TestForumMergeDeps deps;
		deps.surfaces = &surfaces;
		deps.revisor.list = [&] {
			log.push_back(Json::array({"revisor.list"}));
			if (scenario["listFails"].get<bool>()) throw std::runtime_error("down");
			return prs;
		};
		deps.revisor.get = [&](const std::string& pr_id) -> std::optional<MergeTargetPr> {
			log.push_back(Json::array({"revisor.get", pr_id}));
			if (scenario["afterFails"].get<bool>()) throw std::runtime_error("down");
			for (auto pr : prs) {
				if (pr.id != pr_id) continue;
				pr.status = scenario["after"].is_string() ? scenario["after"].get<std::string>() : (merged ? std::string("merged") : pr.status);
				return pr;
			}
			return std::nullopt;
		};
		deps.revisor.merge = [&](const std::string& pr_id) {
			log.push_back(Json::array({"revisor.merge", pr_id}));
			if (const auto* e = dynamic_cast<const pr::RevisorMergeError*>(error.get())) throw *e;
			if (error) throw std::runtime_error(error->what());
			merged = true;
		};
		const bool allowed = scenario["allowed"].get<bool>();
		deps.is_merge_user_allowed = [allowed](const std::string&) { return allowed; };
		const bool ui_fails = scenario["uiFails"].get<bool>();
		deps.ui = TestForumSurfaceUi{
			[&](const TestSurfaceRow& s) {
				log.push_back(Json::array({"ui.refreshControls", s.run_state}));
				if (ui_fails) throw std::runtime_error("ui down");
			},
			[&](const TestSurfaceRow& s, const std::string& content) {
				log.push_back(Json::array({"ui.postNotice", s.run_state, content}));
				if (ui_fails) throw std::runtime_error("ui down");
			}};
		Json warns = Json::array();
		Json infos = Json::array();
		deps.warn = [&warns](const std::string& m) { warns.push_back(m); };
		deps.info = [&infos](const std::string& m) { infos.push_back(m); };
		if (scenario["claimRace"].get<bool>()) db.exec("UPDATE discord_test_surfaces SET run_state = 'merging' WHERE id = " + std::to_string(id));
		const bool update_fails = scenario["updateFails"].get<bool>();
		MergeInteraction interaction;
		interaction.user_id = "111";
		interaction.message_id = scenario["pressedMessageId"];
		interaction.reply = [&log](const std::string& content) { log.push_back(Json::array({"reply", content, true})); };
		interaction.update = [&](MergeView view, const TestSurfaceRow&) {
			log.push_back(Json::array({"update", view_token(view)}));
			if (update_fails) throw std::runtime_error("ack failed");
		};
		interaction.follow_up = [&log](const std::string& content) { log.push_back(Json::array({"followUp", content, true})); };
		interaction.edit_reply = [&log](MergeView view, const TestSurfaceRow&) { log.push_back(Json::array({"editReply", view_token(view)})); };
		merge_test(interaction, surface, deps);
		const auto final = query_rows(db, "SELECT run_state, local_pr_id, status FROM discord_test_surfaces WHERE id = " + std::to_string(id));
		LAPILLI_CHECK(same(log, scenario["log"], "merge log " + name));
		LAPILLI_CHECK(same(warns, scenario["warns"], "merge warns " + name));
		LAPILLI_CHECK(same(infos, scenario["infos"], "merge infos " + name));
		LAPILLI_CHECK(same(final.at(0), scenario["final"], "merge final " + name));
	}
}

LAPILLI_TEST("Revisor が続けているマージは受付を残し、終わったらそのスレッドへ書く (C++ 版だけ)") {
	using End = pr::RevisorSettled::End;
	for (const auto& [end, state, word] : {std::tuple{End::done, "merged", "をマージしました"}, std::tuple{End::failed, "candidate", "衝突"},
			 std::tuple{End::unknown, "merging", "結果が分かりません"}}) {
		TempDb temp;
		auto db = temp.open();
		ensure_test_surface_schema(db);
		TestSurfaceRepository surfaces(temp.open(), "", [] { return std::int64_t{1000}; });
		const auto id = seed_surface(db, Json::object());
		std::vector<std::string> notices;
		int refreshed = 0;
		TestForumMergeDeps deps;
		deps.surfaces = &surfaces;
		deps.revisor.list = [] { return std::vector<MergeTargetPr>{{"lp-42", "LUDIARS/Concordia", 42, "open"}}; };
		deps.revisor.merge = [](const std::string&) { throw pr::RevisorWorkContinues("続いています"); };
		deps.is_merge_user_allowed = [](const std::string&) { return true; };
		deps.ui = TestForumSurfaceUi{[&](const TestSurfaceRow&) { ++refreshed; }, [&](const TestSurfaceRow&, const std::string& text) { notices.push_back(text); }};
		MergeInteraction interaction{"111", "600", [](const std::string&) {}, [](MergeView, const TestSurfaceRow&) {}, [](const std::string&) {},
			[](MergeView, const TestSurfaceRow&) {}};
		merge_test(interaction, surfaces.find_open(id), deps);
		LAPILLI_CHECK_EQ(surfaces.find_open(id)->run_state, std::string("merging"));
		LAPILLI_CHECK(notices.size() == 1 && notices[0].find("続いています") != std::string::npos);

		pr::RevisorSettled settled;
		settled.end = end;
		settled.local_pr_id = "lp-other";
		settled.failure.detail = "衝突しました";
		LAPILLI_CHECK(!settle_late_merge(settled, deps));
		settled.local_pr_id = "lp-42";
		refreshed = 0;
		LAPILLI_CHECK(settle_late_merge(settled, deps));
		LAPILLI_CHECK_EQ(surfaces.find_open(id)->run_state, std::string(state));
		LAPILLI_CHECK(notices.back().find(word) != std::string::npos);
		LAPILLI_CHECK_EQ(refreshed, end == End::unknown ? 0 : 1);
	}
}

LAPILLI_TEST("突き合わせはレポートの投稿と操作面の描画を TS 版と同じ順で呼ぶ") {
	const auto& source = fixture()["document_source"];
	const auto all = build_test_forum_candidates(pr::parse_open_local_prs(Json{{"pullRequests", source["pullRequests"]}}, source["repositories"]));
	const auto candidate_of = [&all](double number) {
		for (const auto& c : all) {
			if (c.pr_number == number) return c;
		}
		throw std::runtime_error("candidate missing");
	};
	const auto terminal_detail = *candidate_of(44).detail;
	for (const auto& scenario : fixture()["reconcile"]) {
		const auto name = scenario["name"].get<std::string>();
		TempDb temp;
		auto db = temp.open();
		ensure_test_surface_schema(db);
		TestSurfaceRepository surfaces(temp.open(), "", [] { return std::int64_t{1000}; });
		for (const auto& seed : scenario["seed"]) {
			seed_surface(db, Json{{"pr_number", seed["pr_number"]}, {"controls_message_id", seed["controls_message_id"]}, {"check_status", seed["check_status"]}});
			auto s = db.prepare("UPDATE discord_test_surfaces SET content_hash = ?, repo_root_path = 'E:/Document/Ars/Concordia', head_branch = 'feat/report' WHERE pr_number = ?");
			s.bind_text(1, seed["content_hash"].get<std::string>());
			s.bind_int64(2, seed["pr_number"].get<std::int64_t>());
			s.run();
		}
		TestForumReconcileInput input;
		for (const auto& number : scenario["candidatePrs"]) input.candidates.push_back(candidate_of(number.get<double>()));
		for (const auto& t : scenario["terminals"]) {
			TestForumTerminal terminal;
			terminal.pull_request_id = t["pullRequestId"].get<std::string>();
			terminal.review_report_version = t["reviewReportVersion"].get<int>();
			terminal.repo_origin = t["repoOrigin"];
			terminal.pr_number = t["prNumber"].get<double>();
			terminal.status = t["status"];
			input.terminals.push_back(terminal);
		}
		Json log = Json::array();
		Json warns = Json::array();
		input.terminal_detail = [&log, &terminal_detail](const std::string& id) {
			log.push_back(Json::array({"getTerminalDetail", id}));
			return terminal_detail;
		};
		input.surfaces = &surfaces;
		int next_thread = 900;
		const bool report_fails = scenario["reportFails"].get<bool>();
		const bool race = scenario["raceToMerging"].get<bool>();
		auto& adapter = input.adapter;
		adapter.create = [&](const TestForumCandidate& c) {
			log.push_back(Json::array({"create", c.pr_number}));
			return std::to_string(next_thread++);
		};
		adapter.update = [&](const TestSurfaceRow& s, const TestForumCandidate& c) { log.push_back(Json::array({"update", s.id, c.pr_number})); };
		adapter.post_review_report = [&](const TestSurfaceRow& s, const TestForumCandidate& c) {
			log.push_back(Json::array({"postReviewReport", s.id, c.pr_number, c.check_status, c.content_hash == "terminal" ? "terminal" : "candidate",
				review_documents(c).size()}));
			if (report_fails) throw std::runtime_error("report failed");
		};
		adapter.post_status_change = [&](const TestSurfaceRow& s, const TestForumCandidate& c) {
			log.push_back(Json::array({"postStatusChange", s.id, s.run_state, c.check_status}));
		};
		adapter.post_merged = [&](const TestSurfaceRow& s, const TestForumTerminal& t) { log.push_back(Json::array({"postMerged", s.id, t.pr_number})); };
		adapter.close = [&](const TestSurfaceRow& s, const std::string& reason) { log.push_back(Json::array({"close", s.id, reason})); };
		adapter.render = [&](const TestSurfaceRow& s) {
			log.push_back(Json::array({"render", s.id, s.run_state}));
			if (race) db.exec("UPDATE discord_test_surfaces SET run_state = 'merging' WHERE id = " + std::to_string(s.id));
			return std::string("700");
		};
		adapter.refresh_controls = [&](const TestSurfaceRow& s) { log.push_back(Json::array({"refreshControls", s.id, s.run_state})); };
		adapter.clear_controls = [&](const TestSurfaceRow& s) { log.push_back(Json::array({"clearControls", s.id})); };
		input.warn = [&warns](const std::string& m) { warns.push_back(m); };
		const auto result = reconcile_test_forum(std::move(input));
		LAPILLI_CHECK(same(reconcile_result_json(result), scenario["result"], "reconcile result " + name));
		LAPILLI_CHECK(same(log, scenario["log"], "reconcile log " + name));
		LAPILLI_CHECK(same(warns, scenario["warns"], "reconcile warns " + name));
		LAPILLI_CHECK(same(query_rows(db, "SELECT id, pr_number, status, close_reason, run_state, controls_message_id, check_status, content_hash IS NOT NULL AS hashed "
										  "FROM discord_test_surfaces ORDER BY id"),
			scenario["rows"], "reconcile rows " + name));
	}
}

LAPILLI_TEST("ボタンの受け口: 部品の読み方・ギルドの外・テスト開始の断り・マージの答え方 (C++ 版だけ)") {
	const Json raw{{"type", 3}, {"id", "100000000000000001"}, {"token", "tok-secret"}, {"application_id", "200000000000000002"}, {"guild_id", "300000000000000003"}, {"channel_id", "700000000000000777"},
		{"member", Json{{"user", Json{{"id", "111111111111111111"}}}}}, {"message", Json{{"id", "600000000000000600"}}}, {"data", Json{{"custom_id", "test:merge:1"}, {"component_type", 2}}}};
	const auto parsed = parse_component_interaction(raw);
	LAPILLI_CHECK(parsed.has_value());
	LAPILLI_CHECK_EQ(parsed->user_id, std::string("111111111111111111"));
	LAPILLI_CHECK_EQ(parsed->message_id, std::string("600000000000000600"));
	auto slash = raw;
	slash["type"] = 2;
	LAPILLI_CHECK(!parse_component_interaction(slash).has_value());
	auto anonymous = raw;
	anonymous.erase("member");
	LAPILLI_CHECK(!parse_component_interaction(anonymous).has_value());

	TempDb temp;
	auto db = temp.open();
	ensure_test_surface_schema(db);
	TestSurfaceRepository surfaces(temp.open(), "", [] { return std::int64_t{1000}; });
	seed_surface(db, Json{{"controls_message_id", "600000000000000600"}});
	Json calls = Json::array();
	TestForumButtonDeps deps;
	deps.guild_id = "300000000000000003";
	deps.responder.callback = [&calls](const ComponentInteraction& i, const Json& body) {
		calls.push_back(Json{{"via", "callback"}, {"token", i.token}, {"body", body}});
	};
	deps.responder.follow_up = [&calls](const ComponentInteraction&, const Json& body) { calls.push_back(Json{{"via", "followUp"}, {"body", body}}); };
	deps.responder.edit_original = [&calls](const ComponentInteraction&, const Json& body) { calls.push_back(Json{{"via", "editOriginal"}, {"body", body}}); };
	deps.merge.surfaces = &surfaces;
	int merges = 0;
	deps.merge.revisor.list = [] { return std::vector<MergeTargetPr>{{"lp-1", "LUDIARS/Concordia", 42, "open"}}; };
	deps.merge.revisor.merge = [&merges](const std::string&) { merges += 1; };
	deps.merge.is_merge_user_allowed = [](const std::string& user) { return user == "111111111111111111"; };

	auto other = *parsed;
	other.custom_id = "ctrl:merge:1";
	LAPILLI_CHECK(!handle_test_forum_component(other, deps));
	LAPILLI_CHECK(calls.empty());

	auto outside = *parsed;
	outside.guild_id = "999999999999999999";
	LAPILLI_CHECK(handle_test_forum_component(outside, deps));
	LAPILLI_CHECK_EQ(calls.at(0)["body"]["data"]["content"].get<std::string>(), std::string(kInteractionOutsideGuild));
	LAPILLI_CHECK_EQ(calls.at(0)["body"]["data"]["flags"].get<int>(), 64);

	auto start = *parsed;
	start.custom_id = "test:start:1";
	LAPILLI_CHECK(handle_test_forum_component(start, deps));
	LAPILLI_CHECK_EQ(calls.at(1)["body"]["data"]["content"].get<std::string>(), std::string(kTestStartUnavailableReply));

	auto select = *parsed;
	select.component_type = 3;
	LAPILLI_CHECK(handle_test_forum_component(select, deps));
	LAPILLI_CHECK_EQ(calls.at(2)["body"]["data"]["content"].get<std::string>(), std::string(kTestControlLegacyReply));

	auto missing = *parsed;
	missing.custom_id = "test:merge:99";
	LAPILLI_CHECK(handle_test_forum_component(missing, deps));
	LAPILLI_CHECK_EQ(calls.at(3)["body"]["data"]["content"].get<std::string>(), std::string("このテスト候補は既に閉じられたため操作できません。"));

	//押されたのは操作面 (600): 受付は type 7 で操作面を描き直し、続きは本人にだけ
	LAPILLI_CHECK(handle_test_forum_component(*parsed, deps));
	LAPILLI_CHECK_EQ(calls.at(4)["body"]["type"].get<int>(), 7);
	LAPILLI_CHECK(calls.at(4)["body"]["data"]["components"].empty());
	LAPILLI_CHECK_EQ(calls.at(5)["via"].get<std::string>(), std::string("followUp"));
	LAPILLI_CHECK_EQ(calls.at(5)["body"]["flags"].get<int>(), 64);
	LAPILLI_CHECK_EQ(merges, 1);
	//二度押し: 受付済みなので Revisor へは頼まない
	LAPILLI_CHECK(handle_test_forum_component(*parsed, deps));
	LAPILLI_CHECK_EQ(merges, 1);
	//token は答えの URL にだけ使い、本文には載せない
	for (const auto& call : calls) LAPILLI_CHECK(call["body"].dump().find("tok-secret") == std::string::npos);
}

LAPILLI_TEST("操作面と状態の知らせのボタンは、受付前の Test OK かつマージできるときだけ") {
	const auto& source = fixture()["document_source"];
	const auto all = build_test_forum_candidates(pr::parse_open_local_prs(Json{{"pullRequests", source["pullRequests"]}}, source["repositories"]));
	for (const auto& c : all) {
		const bool mergeable = c.check_status == "test_ok" && c.detail && c.detail->mergeable;
		LAPILLI_CHECK_EQ(has_merge_controls(c), mergeable);
		LAPILLI_CHECK_EQ(status_change_components(c, 5, "candidate").size(), mergeable ? std::size_t{1} : std::size_t{0});
		LAPILLI_CHECK(status_change_components(c, 5, "merging").empty());
	}
	TestSurfaceRow row;
	row.id = 5;
	row.run_state = "testing";
	const auto controls = render_test_forum_controls(row);
	LAPILLI_CHECK_EQ(controls.components.at(0)["components"].at(0)["custom_id"].get<std::string>(), std::string("test:merge:5"));
	row.run_state = "merged";
	const auto merged = render_test_forum_controls(row);
	LAPILLI_CHECK(merged.components.empty());
	LAPILLI_CHECK(merged.content.find("マージ済み") != std::string::npos);
}
