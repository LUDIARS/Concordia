// Domain: knowledge-flow
#include "knowledge/store.hpp"

#include "shared/unicode.hpp"

#include <lapilli/text.hpp>

#include <stdexcept>

namespace concordia::knowledge {

namespace {

std::string text_at(const Json& row, const char* key) { return org::text_of(row, key).value_or(""); }
std::int64_t integer_at(const Json& row, const char* key) {
	const auto found = row.find(key);
	return found != row.end() && found->is_number_integer() ? found->get<std::int64_t>() : 0;
}

void add_notification(org::Tx& tx, const std::string& id, const std::string& channel, const std::string& thread, const std::string& text) {
	tx.exec("INSERT INTO knowledge_flow_notifications(id,channel,thread,text) VALUES (?,?,?,?)", {id, channel, thread, text});
}

//公開先に決めた Discord のチャンネルの記事なら、Memoria への登録とスレッドに添える資料を予約する
void queue_materials(org::Tx& tx, const org::Clock& clock, std::int64_t id, const std::string& title, const std::string& url, const Json& evaluation, bool skill) {
	const auto target = tx.first("SELECT r.channel,r.thread_ts FROM knowledge_flow_receipts r JOIN knowledge_flow_publication_channel p ON r.channel='discord:'||p.guild||':'||p.channel "
								 "WHERE r.article_id=? ORDER BY r.duplicate,r.rowid LIMIT 1", {id});
	if (!target) return;
	tx.exec("INSERT INTO knowledge_flow_memoria_publications(article_id,publication_key) VALUES (?,?)", {id, clock.new_uuid()});
	const auto notice = "approved-materials-" + std::to_string(id);
	std::vector<std::string> parts = {"# " + title, text_at(evaluation, "summary"), "## 適用条件", text_at(evaluation, "conditions"), "## 反例", text_at(evaluation, "counterexamples"), "## 根拠"};
	for (const auto& claim : evaluation.at("claims")) parts.push_back("- " + text_at(claim, "statement") + " — " + text_at(claim, "sourceUrl"));
	parts.push_back("原記事 " + url);
	const auto put = [&](const char* name, const std::string& markdown) { tx.exec("INSERT INTO knowledge_flow_thread_materials(notice,name,markdown) VALUES (?,?,?)", {notice, name, markdown}); };
	put("MEMORY.md", lapilli::text::js_join(parts, "\n\n"));
	if (skill) put("SKILL.md", text_at(tx.first("SELECT markdown FROM knowledge_flow_documents WHERE article_id=? AND kind='skill'", {id}).value(), "markdown"));
	add_notification(tx, notice, text_at(*target, "channel"), text_at(*target, "thread_ts"), "記事 #" + std::to_string(id) + " の採用資料 · " + title);
}

//採用した記事の文書 (ナレッジ・手順書・AI スキル)
void write_documents(org::Tx& tx, std::int64_t id, const Json& page, const Json& evaluation, const std::string& document, bool skill) {
	const auto put = [&](const char* kind, const std::string& markdown) { tx.exec("INSERT INTO knowledge_flow_documents(article_id,kind,markdown) VALUES (?,?,?)", {id, kind, markdown}); };
	put("knowledge", document);
	if (evaluation.at("technical") != Json(true)) return;
	std::vector<std::string> parts = {"# " + text_at(page, "title"), text_at(evaluation, "conditions")};
	std::size_t step = 0;
	for (const auto& s : evaluation.at("steps")) parts.push_back(std::to_string(++step) + ". " + text_at(s, "statement") + "\n   出典 " + text_at(s, "sourceUrl"));
	parts.push_back("原記事 " + text_at(page, "url"));
	const auto procedure = lapilli::text::js_join(parts, "\n\n");
	put("procedure", procedure);
	if (skill) put("skill", "---\nname: article-" + std::to_string(id) + "\ndescription: " + lapilli::json::stringify(evaluation.at("summary")) + "\n---\n\n" + procedure);
}

} // namespace

void ensure_schema(lapilli::sqlite::Database& db) {
	static constexpr std::pair<const char*, const char*> kTables[] = {
		{"knowledge_flow_notifications", "CREATE TABLE IF NOT EXISTS knowledge_flow_notifications (id TEXT PRIMARY KEY, channel TEXT NOT NULL, thread TEXT NOT NULL, text TEXT NOT NULL, "
										 "state TEXT NOT NULL DEFAULT 'pending', retry_after INTEGER NOT NULL DEFAULT 0)"},
		{"knowledge_flow_articles", "CREATE TABLE IF NOT EXISTS knowledge_flow_articles (id INTEGER PRIMARY KEY, url TEXT NOT NULL UNIQUE, state TEXT NOT NULL DEFAULT 'open', "
									"received_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)"},
		{"knowledge_flow_receipts", "CREATE TABLE IF NOT EXISTS knowledge_flow_receipts (team TEXT NOT NULL, channel TEXT NOT NULL, event_id TEXT NOT NULL, message_ts TEXT NOT NULL, thread_ts TEXT NOT NULL, "
									"article_id INTEGER NOT NULL REFERENCES knowledge_flow_articles(id), duplicate INTEGER NOT NULL, PRIMARY KEY(team, channel, event_id, article_id))"},
		{"knowledge_flow_memoria_publications", "CREATE TABLE IF NOT EXISTS knowledge_flow_memoria_publications (article_id INTEGER PRIMARY KEY, publication_key TEXT NOT NULL UNIQUE, remote_id INTEGER, "
												"next_attempt INTEGER NOT NULL DEFAULT 0)"},
		{"knowledge_flow_publication_channel", "CREATE TABLE IF NOT EXISTS knowledge_flow_publication_channel (singleton INTEGER PRIMARY KEY CHECK(singleton=1), guild TEXT NOT NULL, channel TEXT NOT NULL)"},
		{"knowledge_flow_thread_materials", "CREATE TABLE IF NOT EXISTS knowledge_flow_thread_materials (notice TEXT NOT NULL, name TEXT NOT NULL, markdown TEXT NOT NULL, PRIMARY KEY(notice,name))"},
		{"knowledge_flow_jobs", "CREATE TABLE IF NOT EXISTS knowledge_flow_jobs (article_id INTEGER PRIMARY KEY, request_id TEXT NOT NULL UNIQUE, task_ref TEXT, repo TEXT, attempts INTEGER DEFAULT 0, "
								"body_hash TEXT, page TEXT, report TEXT, error TEXT, sync_status TEXT, retry_after INTEGER DEFAULT 0, generation INTEGER NOT NULL DEFAULT 0);"
								"CREATE INDEX IF NOT EXISTS knowledge_flow_hash ON knowledge_flow_jobs(body_hash)"},
		{"knowledge_flow_decisions", "CREATE TABLE IF NOT EXISTS knowledge_flow_decisions (id INTEGER PRIMARY KEY, article_id INTEGER NOT NULL, action TEXT NOT NULL, document TEXT NOT NULL, actor TEXT NOT NULL, "
									 "decided_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)"},
		{"knowledge_flow_documents", "CREATE TABLE IF NOT EXISTS knowledge_flow_documents (article_id INTEGER NOT NULL, kind TEXT NOT NULL, markdown TEXT NOT NULL, PRIMARY KEY(article_id,kind))"},
		{"knowledge_flow_channels", "CREATE TABLE IF NOT EXISTS knowledge_flow_channels (platform TEXT NOT NULL, team TEXT NOT NULL, channel TEXT NOT NULL, PRIMARY KEY(platform,team,channel))"},
		{"knowledge_flow_settings", "CREATE TABLE IF NOT EXISTS knowledge_flow_settings (name TEXT PRIMARY KEY, value TEXT NOT NULL)"},
		{"knowledge_flow_stages", "CREATE TABLE IF NOT EXISTS knowledge_flow_stages (article_id INTEGER NOT NULL, generation INTEGER NOT NULL, stage TEXT NOT NULL, result TEXT NOT NULL, saved_at INTEGER NOT NULL, "
								  "PRIMARY KEY(article_id,generation,stage))"},
	};
	for (const auto& [name, ddl] : kTables) org::ensure_table(db, name, ddl);
}

const std::vector<std::string>& integer_columns() {
	static const std::vector<std::string> columns = {"id", "article_id", "seq", "attempts", "generation", "duplicate", "retry_after", "next_attempt", "remote_id", "saved_at"};
	return columns;
}

std::vector<WatchTarget> watched_channels(org::Store& store) {
	std::vector<WatchTarget> out;
	for (const auto& row : store.read([](org::Tx& tx) { return tx.query("SELECT platform,team,channel FROM knowledge_flow_channels ORDER BY platform,team,channel"); })) {
		out.push_back({text_at(row, "platform"), text_at(row, "team"), text_at(row, "channel")});
	}
	return out;
}

bool is_watched(org::Store& store, const WatchTarget& target) {
	return store.read([&](org::Tx& tx) { return tx.first("SELECT platform FROM knowledge_flow_channels WHERE platform=? AND team=? AND channel=?", {target.platform, target.team, target.channel}); }).has_value();
}

void change_watch(org::Store& store, const WatchTarget& target, bool add) {
	store.write([&](org::Tx& tx) {
		return tx.exec(add ? "INSERT INTO knowledge_flow_channels (platform,team,channel) VALUES (?,?,?) ON CONFLICT DO NOTHING" : "DELETE FROM knowledge_flow_channels WHERE platform=? AND team=? AND channel=?",
			{target.platform, target.team, target.channel});
	});
}

bool auto_receive(org::Store& store) {
	const auto row = store.read([](org::Tx& tx) { return tx.first("SELECT value FROM knowledge_flow_settings WHERE name='auto_receive'"); });
	return row && text_at(*row, "value") == "1";
}

void set_auto_receive(org::Store& store, bool enabled) {
	store.write([&](org::Tx& tx) {
		return tx.exec("INSERT INTO knowledge_flow_settings(name,value) VALUES ('auto_receive',?) ON CONFLICT(name) DO UPDATE SET value=excluded.value", {enabled ? "1" : "0"});
	});
}

void receive_articles(org::Store& store, const Receipt& receipt) {
	if (receipt.event_id.empty()) throw std::runtime_error("Missing Slack event identity");
	store.write([&](org::Tx& tx) {
		for (const auto& url : receipt.submission.urls) {
			const bool duplicate = tx.exec("INSERT INTO knowledge_flow_articles(url) VALUES (?) ON CONFLICT(url) DO NOTHING", {url}) == 0;
			const auto id = integer_at(tx.first("SELECT id FROM knowledge_flow_articles WHERE url=?", {url}).value(), "id");
			if (receipt.once_per_message &&
				tx.first("SELECT article_id FROM knowledge_flow_receipts WHERE team=? AND channel=? AND message_ts=? AND article_id=?", {receipt.team, receipt.channel, receipt.submission.ts, id})) {
				continue;
			}
			const auto added = tx.first("INSERT INTO knowledge_flow_receipts(team,channel,event_id,message_ts,thread_ts,article_id,duplicate) VALUES (?,?,?,?,?,?,?) ON CONFLICT DO NOTHING RETURNING rowid AS seq",
				{receipt.team, receipt.channel, receipt.event_id, receipt.submission.ts, receipt.submission.thread, id, duplicate ? 1 : 0});
			if (!added) continue;
			add_notification(tx, (duplicate ? "duplicate-" : "receipt-") + std::to_string(integer_at(*added, "seq")), receipt.channel, receipt.submission.thread,
				duplicate ? "重複 · 記事 #" + std::to_string(id) : "記事 #" + std::to_string(id) + " を受け付けました。ナレッジとして取り込みます。");
		}
		return true;
	});
}

void seed_jobs(org::Store& store, const org::Clock& clock) {
	store.write([&](org::Tx& tx) {
		for (const auto& row : tx.query("SELECT id FROM knowledge_flow_articles WHERE id NOT IN (SELECT article_id FROM knowledge_flow_jobs)")) {
			tx.exec("INSERT INTO knowledge_flow_jobs(article_id,request_id) VALUES (?,?)", {row.at("id"), clock.new_uuid()});
		}
		for (const auto& row : tx.query("SELECT rowid AS seq,article_id,channel,thread_ts FROM knowledge_flow_receipts WHERE duplicate=1 AND ('duplicate-'||rowid) NOT IN (SELECT id FROM knowledge_flow_notifications)")) {
			add_notification(tx, "duplicate-" + std::to_string(integer_at(row, "seq")), text_at(row, "channel"), text_at(row, "thread_ts"), "重複 · 記事 #" + std::to_string(integer_at(row, "article_id")));
		}
		return true;
	});
}

void notify_article(org::Tx& tx, const org::Clock& clock, std::int64_t article_id, const std::string& body) {
	const auto target = tx.first("SELECT channel,thread_ts FROM knowledge_flow_receipts WHERE article_id=? AND duplicate=0 LIMIT 1", {article_id});
	if (!target) throw std::runtime_error("the article has no receipt");
	const auto channel = text_at(*target, "channel");
	const auto chars = shared::to_code_points(body);
	const std::size_t size = channel.starts_with("discord:") ? 1000 : 3000;
	for (std::size_t at = 0; at < chars.size(); at += size) {
		add_notification(tx, clock.new_uuid(), channel, text_at(*target, "thread_ts"), shared::from_code_points(std::u32string_view(chars).substr(at, size)));
	}
}

void decide(org::Store& store, const org::Clock& clock, std::int64_t id, const std::string& action, const std::string& actor) {
	store.write([&](org::Tx& tx) {
		const auto row = tx.first("SELECT a.state,j.report,j.page,j.attempts FROM knowledge_flow_articles a JOIN knowledge_flow_jobs j ON a.id=j.article_id WHERE a.id=?", {id});
		const auto state = row ? text_at(*row, "state") : "";
		if (!row || !(state == "review" || is_held(state, integer_at(*row, "attempts")))) throw DecisionRefused("現在の状態では操作できません");
		if (action == "retry") {
			//再分析は世代を進め、本文の取得からやり直す
			tx.exec("UPDATE knowledge_flow_jobs SET attempts=0,error=NULL,retry_after=0,sync_status='pending',report=NULL,generation=generation+1 WHERE article_id=?", {id});
			tx.exec("UPDATE knowledge_flow_articles SET state='open' WHERE id=?", {id});
			clear_stages(tx, id);
			return true;
		}
		const bool skip = action == "skip";
		const bool skill = action == "skill";
		const auto report = lapilli::json::try_parse(text_at(*row, "report"));
		const auto page = lapilli::json::try_parse(text_at(*row, "page"));
		if (state != "review" || !report || !page || !(skip || skill || action == "adopt")) throw DecisionRefused("操作できません");
		const auto& evaluation = report->at("evaluation");
		if (!skip && (evaluation.at("verdict") != Json("採用候補") || (skill && evaluation.at("technical") != Json(true)))) throw DecisionRefused("採用条件を満たしていません");
		const auto document = render_report(id, text_at(*page, "title"), *report) + "\n原記事 " + text_at(*page, "url");
		if (!skip) {
			write_documents(tx, id, *page, evaluation, document, skill);
			queue_materials(tx, clock, id, text_at(*page, "title"), text_at(*page, "url"), evaluation, skill);
		}
		tx.exec("INSERT INTO knowledge_flow_decisions(article_id,action,document,actor) VALUES (?,?,?,?)", {id, action, document, actor});
		tx.exec("UPDATE knowledge_flow_jobs SET sync_status='done' WHERE article_id=?", {id});
		tx.exec("UPDATE knowledge_flow_articles SET state='done' WHERE id=?", {id});
		notify_article(tx, clock, id, "記事 #" + std::to_string(id) + " · " + (skip ? "見送り" : skill ? "ナレッジ・手順書・AIスキル採用" : "採用"));
		return true;
	});
}

std::vector<Material> delivery_materials(org::Store& store, const std::string& notice) {
	std::vector<Material> out;
	for (const auto& row : store.read([&](org::Tx& tx) { return tx.query("SELECT name,markdown FROM knowledge_flow_thread_materials WHERE notice=? ORDER BY name", {notice}); })) {
		out.push_back({text_at(row, "name"), text_at(row, "markdown")});
	}
	return out;
}

std::optional<std::string> adopted_document(org::Store& store, std::int64_t article_id, const std::string& kind) {
	const auto row = store.read([&](org::Tx& tx) { return tx.first("SELECT markdown FROM knowledge_flow_documents WHERE article_id=? AND kind=?", {article_id, kind}); });
	return row ? org::text_of(*row, "markdown") : std::nullopt;
}

bool retry_delivery(org::Store& store, std::int64_t seq) {
	return store.write([&](org::Tx& tx) { return tx.exec("UPDATE knowledge_flow_notifications SET state='pending',retry_after=0 WHERE rowid=? AND state='failed'", {seq}); }) > 0;
}

std::optional<Json> stage_result(org::Tx& tx, std::int64_t article_id, std::int64_t generation, const std::string& stage) {
	const auto row = tx.first("SELECT result FROM knowledge_flow_stages WHERE article_id=? AND generation=? AND stage=?", {article_id, generation, stage});
	return row ? lapilli::json::try_parse(text_at(*row, "result")) : std::nullopt;
}

void save_stage(org::Tx& tx, std::int64_t article_id, std::int64_t generation, const std::string& stage, const Json& result, std::int64_t now_ms) {
	tx.exec("INSERT INTO knowledge_flow_stages(article_id,generation,stage,result,saved_at) VALUES (?,?,?,?,?) ON CONFLICT(article_id,generation,stage) DO UPDATE SET result=excluded.result,saved_at=excluded.saved_at",
		{article_id, generation, stage, lapilli::json::stringify(result), now_ms});
}

void clear_stages(org::Tx& tx, std::int64_t article_id) { tx.exec("DELETE FROM knowledge_flow_stages WHERE article_id=?", {article_id}); }

} // namespace concordia::knowledge
