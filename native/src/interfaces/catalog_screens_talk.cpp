// Domain: http-interface
// 操作の一覧のうち、Cc の画面だけが使う物 (会話・作業ログ・道具)。処理と許可は /v1 の口が持つ。
#include "interfaces/catalog_parts.hpp"

namespace concordia::interfaces {

namespace {

//動いている自分のセッションと、Cc の AI との会話 (http/session_chat_routes)
void add_chat(std::vector<Operation>& out) {
	out.push_back(screen(read("chat", "peers", "/v1/chat/sessions", "話せる相手の一覧 (自分の Nexus で動いているセッションと、Cc の AI との会話)")));
	out.push_back(screen(read("chat", "assistant", "/v1/chat/assistant", "Cc の AI との会話を、自分の Nexus に開いてもらえるか")));
	out.push_back(screen(read("chat", "talk", "/v1/chat/sessions/:site/:run", "1 つのセッションとの会話。読んでいる間だけ、Nexus から文が届く",
		{in_path("site"), in_path("run"), query(described(text("after", 1, 200), "前の答えの cursor。その後に変わった文だけが返る。知らない値なら全部が返る"))})));
	out.push_back(screen(read("chat", "result", "/v1/chat/requests/:request_id", "送った物が届いたか。送ってから 10 分だけ残る", {in_path("request_id", 100)})));
	out.push_back(screen(human("chat", "open", "POST", "/v1/chat/assistant/sessions", "Cc の AI との会話を、自分の Nexus に開いてもらう", {request_id("request_id"), body_optional(text("site_id", 1, 200))})));
	out.push_back(screen(human("chat", "send", "POST", "/v1/chat/sessions/:site/:run/messages", "セッションへ文を送る", {in_path("site"), in_path("run"), request_id("request_id"), body(text("text", 1, 8000))})));
	out.push_back(screen(human("chat", "reply", "POST", "/v1/chat/sessions/:site/:run/replies", "セッションの質問と許可の確認に答える",
		{in_path("site"), in_path("run"), request_id("request_id"), body(text("prompt_id", 1, 200)), body_optional(described(json_value("choices"), "選んだ番号 (0 から) の並び。12 個まで")), body_optional(text("text", 1, 8000))})));
	out.push_back(screen(human("chat", "control", "POST", "/v1/chat/sessions/:site/:run/control", "セッションの今の作業を止める (interrupt)・セッションを終える (end)",
		{in_path("site"), in_path("run"), request_id("request_id"), body(choice("action", {"interrupt", "end"}))})));
}

//共通ルール。rules.list は有効な物だけなので、無効の物も入る一覧を別に持つ
void add_harness_rules(std::vector<Operation>& out) {
	const auto order = [] { return body_optional(integer("sort_order", -1'000'000, 1'000'000)); };
	out.push_back(screen(read("harness-rules", "list", "/v1/harness-rules", "共通ルールの全部 (無効の物も)。team_id・department_id を渡すと、全体の物とそこの物",
		{{Where::Query, choice("all", {"1"})}, query(text("team_id", 1, 200)), query(text("department_id", 1, 200)), query(choice("scope", {"all"}))})));
	out.push_back(screen(human("harness-rules", "add", "POST", "/v1/harness-rules", "共通ルールを足す",
		{body(choice("kind", {"allow", "block"})), body_optional(text("title", 0, 120)), body(text("description", 1, 8000)), body_optional(flag("enabled")), order(),
			body_optional(nullable(text("team_id", 1, 200))), body_optional(nullable(text("department_id", 1, 200)))})));
	out.push_back(screen(human("harness-rules", "edit", "PATCH", "/v1/harness-rules/:id", "共通ルールを直す・有効と無効を切り替える",
		{in_path("id"), body_optional(choice("kind", {"allow", "block"})), body_optional(text("title", 0, 120)), body_optional(text("description", 1, 8000)), body_optional(flag("enabled")), order()})));
	out.push_back(screen(human("harness-rules", "remove", "DELETE", "/v1/harness-rules/:id", "共通ルールを消す。初めからある物は消せない", {in_path("id")})));
}

//作業の種類ごとの手引きと、差し込みの文 (http/inject_routes)。expected_* は、読んだ時の版。違えば断る
void add_injects(std::vector<Operation>& out) {
	const auto revision = [] { return body(described(text("expected_revision", 64, 64), "読んだ時の revision")); };
	const auto version = [] { return body_optional(described(nullable(integer("expected_version_id", 1, 9'007'199'254'740'991)), "読んだ時の history_version_id")); };
	out.push_back(screen(read("inject-manuals", "list", "/v1/admin/inject-manuals", "作業の種類ごとに差し込む手引き")));
	out.push_back(screen(human("inject-manuals", "put", "PUT", "/v1/admin/inject-manuals/:kind", "手引きを直す", {in_path("kind", 40), body(text("content", 0, 32'768))})));
	out.push_back(screen(read("inject-sources", "list", "/v1/admin/inject-sources", "差し込みの文の一覧 (本文は無い)")));
	out.push_back(screen(read("inject-sources", "get", "/v1/admin/inject-sources/:id", "差し込みの文 1 件", {in_path("id")})));
	out.push_back(screen(human("inject-sources", "put", "PUT", "/v1/admin/inject-sources/:id", "差し込みの文を直す。新しい版になる", {in_path("id"), body(text("content", 0, 32'768)), revision(), version()})));
	out.push_back(screen(human("inject-sources", "restore-default", "POST", "/v1/admin/inject-sources/:id/restore", "差し込みの文を、初めの文に戻す。新しい版になる", {in_path("id"), revision(), version()})));
	out.push_back(screen(read("inject-sources", "history", "/v1/admin/inject-sources/:id/history", "差し込みの文の版の一覧 (新しい順。本文は無い)",
		{in_path("id"), query(described(text("before", 1, 20), "この番号より前の版")), query(described(text("limit", 1, 2), "1 から 50。省くと 20"))})));
	out.push_back(screen(read("inject-sources", "version", "/v1/admin/inject-sources/:id/history/:version", "差し込みの文の 1 つの版と、その前の版", {in_path("id"), in_path("version", 20)})));
	out.push_back(screen(human("inject-sources", "restore-version", "POST", "/v1/admin/inject-sources/:id/history/:version/restore", "前の版の文に戻す。新しい版になる", {in_path("id"), in_path("version", 20), revision(), version()})));
	out.push_back(screen(human("inject-sources", "accept-file", "POST", "/v1/admin/inject-sources/:id/history/file-outcome/resolve", "書けたか分からないまま止まっているファイルを、今の中身で確定する",
		{in_path("id"), body(text("operation_id", 36, 36)), revision(), version()})));
}

//部署のセッションが何をするか (http/use_case_routes)
void add_use_cases(std::vector<Operation>& out) {
	const auto fields = [](bool patch) {
		const auto need = [patch](Field field) { return patch ? body_optional(std::move(field)) : body(std::move(field)); };
		return std::vector<Input>{need(text("name", 1, 100)), need(text("slug", 1, 100)), need(choice("format", {"chores", "qa", "sparring", "research-report", "planning-adjustment"})), body_optional(text("summary", 0, 2000)),
			body_optional(choice("work_mode", {"edit", "read-only"})), body_optional(text("pre_data", 0, 50'000)), body_optional(flag("use_requester_profile")), body_optional(flag("intake_enabled"))};
	};
	auto edit = fields(true);
	edit.insert(edit.begin(), in_path("id"));
	out.push_back(screen(read("use-cases", "list", "/v1/use-cases", "使い方 (部署のセッションが何をするか) の一覧", {query(choice("include_archived", {"1"}))})));
	out.push_back(screen(read("use-cases", "formats", "/v1/use-cases/formats", "使い方の雛形")));
	out.push_back(screen(read("use-cases", "get", "/v1/use-cases/:id", "使い方 1 件", {in_path("id")})));
	out.push_back(screen(human("use-cases", "add", "POST", "/v1/use-cases", "雛形から使い方を作る", fields(false))));
	out.push_back(screen(human("use-cases", "edit", "PATCH", "/v1/use-cases/:id", "使い方を直す", std::move(edit))));
	out.push_back(screen(human("use-cases", "retire", "POST", "/v1/use-cases/:id/archive", "使い方を廃止にする", {in_path("id")})));
	out.push_back(screen(human("use-cases", "bring-back", "POST", "/v1/use-cases/:id/restore", "廃止にした使い方を戻す", {in_path("id")})));
	out.push_back(screen(human("use-cases", "remove", "DELETE", "/v1/use-cases/:id", "使い方を消す。部署が使っている物は消せない", {in_path("id")})));
	out.push_back(screen(read("use-case-fixes", "list", "/v1/use-cases/:id/corrections", "使い方への、人の訂正 (新しい順)",
		{in_path("id"), query(described(text("subsidiary_id", 1, 120), "会社の ID。hq は本社。省くと全部")), query(choice("include_inactive", {"1"}))})));
	out.push_back(screen(human("use-case-fixes", "add", "POST", "/v1/use-cases/:id/corrections", "人の訂正を足す",
		{in_path("id"), body_optional(nullable(text("subsidiary_id", 1, 120))), body_optional(text("question", 0, 4000)), body(text("correction", 1, 8000)), body_optional(text("author", 0, 200))})));
	out.push_back(screen(human("use-case-fixes", "edit", "PATCH", "/v1/use-cases/:id/corrections/:fix", "人の訂正を直す・有効と無効を切り替える",
		{in_path("id"), in_path("fix"), body_optional(text("question", 0, 4000)), body_optional(text("correction", 1, 8000)), body_optional(flag("active"))})));
	out.push_back(screen(human("use-case-fixes", "remove", "DELETE", "/v1/use-cases/:id/corrections/:fix", "人の訂正を消す", {in_path("id"), in_path("fix")})));
}

//辞書にある物から作る一覧 (http/setup_routes・http/dictionary_routes)。見るだけ
void add_shelf(std::vector<Operation>& out) {
	out.push_back(screen(read("skills", "records", "/v1/skills", "リポジトリごとのスキルの今の記録と、危なさ・育ちの点")));
	out.push_back(screen(read("skills", "history", "/v1/skills/history", "1 つのスキルの記録 (新しい順に 50 件)", {{Where::Query, text("repo_path", 1, 1000)}, query(text("skill_name", 1, 64))})));
	out.push_back(screen(read("dev-tools", "mcp", "/v1/developer-tools/catalog", "組織の辞書にある MCP の道具")));
	out.push_back(screen(read("dev-tools", "commands", "/v1/developer-tools/commands", "組織の辞書にある共通コマンド")));
	out.push_back(screen(read("dev-tools", "script-projects", "/v1/developer-tools/scripts/projects", "スクリプトを見られるプロジェクト")));
	out.push_back(screen(read("dev-tools", "scripts", "/v1/developer-tools/scripts", "1 つのプロジェクトで使えるスクリプト", {{Where::Query, text("code", 1, 64)}})));
	out.push_back(screen(read("library", "list", "/v1/library", "メモリとスキルの置き場と、その中身の一覧", {query(text("source", 1, 300))})));
	out.push_back(screen(read("library", "content", "/v1/library/content", "置き場の 1 つの中身", {{Where::Query, text("source", 1, 300)}, {Where::Query, text("path", 1, 1000)}, query(choice("archived", {"1"}))})));
	out.push_back(screen(read("library", "archived", "/v1/library/archived", "置き場の、退避した物の控え", {{Where::Query, text("source", 1, 300)}})));
}

} // namespace

void add_screens_talk(std::vector<Operation>& out) {
	add_chat(out);
	add_harness_rules(out);
	add_injects(out);
	add_use_cases(out);
	add_shelf(out);
}

} // namespace concordia::interfaces
