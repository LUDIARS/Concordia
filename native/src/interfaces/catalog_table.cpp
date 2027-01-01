// Domain: http-interface
// 操作の一覧の中身。並びは CLI の help と仕様書の表の順。
// 足すときの決まり: 1 つの動作を 1 行にする (action を渡す形にしない)。承認・却下・答え・マージ・設定・予算・削除・作業を直に渡す物は Human。
// 直したら `concordia-cli catalog --markdown` で spec/feature/cc-interfaces.md の表を書き直す。
#include "interfaces/catalog.hpp"

namespace concordia::interfaces {

namespace {

Input in_path(const char* name, std::size_t max = 200) { return {Where::Path, text(name, 1, max)}; }
Input query(Field field) { return {Where::Query, optional(std::move(field))}; }
Input body(Field field) { return {Where::Body, std::move(field)}; }
Input body_optional(Field field) { return {Where::Body, optional(std::move(field))}; }

Input limit(std::int64_t max) { return query(integer("limit", 1, max)); }
Input request_id(const char* name) { return body(described(text(name, 1, 100), "送り直しても 1 度だけにするための ID。結果が分からないときは同じ ID で送り直す")); }

Operation read(const char* group, const char* verb, const char* path, const char* summary, std::vector<Input> inputs = {}) {
	return {group, verb, Level::Read, "GET", path, summary, std::move(inputs), Json(nullptr), ""};
}
Operation write(const char* group, const char* verb, const char* method, const char* path, const char* summary, std::vector<Input> inputs = {}) {
	return {group, verb, Level::Write, method, path, summary, std::move(inputs), Json(nullptr), ""};
}
Operation human(const char* group, const char* verb, const char* method, const char* path, const char* summary, std::vector<Input> inputs = {}, Json fixed = Json(nullptr)) {
	return {group, verb, Level::Human, method, path, summary, std::move(inputs), std::move(fixed), ""};
}
Operation web_only(Operation operation, const char* reason) {
	operation.web_only = reason;
	return operation;
}

Input actor() { return body(described(text("actor", 1, 100), "決めた人")); }

void add_cards(std::vector<Operation>& out) {
	out.push_back(read("cards", "list", "/v1/control/cards", "管制カード (人の判断と作業) の一覧", {query(choice("state", {"open", "closed", "all", "discarded"}))}));
	out.push_back(write("cards", "triage", "PATCH", "/v1/control/cards/:id", "カードの優先度・担当・催促を決める",
		{in_path("id"), body_optional(choice("priority", {"high", "normal", "low"})), body_optional(text("assignee", 0, 100)), body_optional(text("remind_at", 1, 40)),
			body_optional(text("reminder_text", 0, 400)), body_optional(text("group", 0, 100))}));
	out.push_back(human("cards", "done", "PATCH", "/v1/control/cards/:id", "人の作業のカードを「済み」にする", {in_path("id"), body_optional(text("actor", 1, 100))}, Json{{"done", true}}));
	out.push_back(web_only(human("cards", "answer", "POST", "/v1/control/cards/:id/answer", "判断カードに答える", {in_path("id"), body(text("answer", 1, 2000))}), "名乗った本人だけなので画面から"));
}

void add_work(std::vector<Operation>& out) {
	out.push_back(read("work", "list", "/v1/nexus/work", "作業の一覧。mine は自分の分、org は組織全体の件数と状態", {query(choice("scope", {"mine", "org"}))}));
	out.push_back(read("work", "repos", "/v1/work/repos", "プロジェクトごとの作業"));
	out.push_back(write("work", "propose", "POST", "/v1/instructions/desk-requests", "作業を提案する。人が判断カードで承認するまで始まらない",
		{request_id("request_id"), body(described(choice("agent", {"dots", "duet", "muse", "grok", "gemini"}), "出し手の名前")), body(described(text("body", 1, 20'000), "頼む内容")),
			body_optional(described(text("project", 1, 100), "プロジェクトのコード")), body_optional(text("title", 1, 400))}));
	out.push_back(read("sessions", "list", "/v1/monitor", "動いている・途絶えた・終わった走行"));
	out.push_back(read("sessions", "conflicts", "/v1/monitor/conflicts", "同じプロジェクトで動いている走行",
		{{Where::Query, text("repo", 1, 300)}, query(text("branch", 1, 200)), query(text("exclude_session", 1, 200))}));
	out.push_back(read("machines", "list", "/v1/machines", "機械ごとの様子。報告の無い機械は unknown"));
	out.push_back(read("tasks", "list", "/v1/federation/tasks", "連合の台帳の作業と、受け手の様子"));
	out.push_back(read("tasks", "get", "/v1/federation/tasks/:id", "台帳の作業 1 件と、配れない理由", {in_path("id")}));
	out.push_back(human("tasks", "submit", "POST", "/v1/federation/tasks", "提案と承認を通さずに、台帳へ作業を直に載せる",
		{body(text("project", 1, 100)), body(text("provider", 1, 100)), body(text("brief", 1, 8000)), body(choice("data_class", {"public", "internal", "confidential", "customer-data", "personal-data"})),
			body(described(flag("untrusted_input"), "外の人の文が混ざるか。true なら専用ランナーだけが受ける")),
			body_optional(described(text("approval", 1, 2000), "個人情報 (personal-data) を渡してよいという返事の文。無ければ専用ランナーだけが受ける"))}));
}

void add_desk(std::vector<Operation>& out) {
	out.push_back(read("desk", "list", "/v1/desk/requests", "依頼窓口の依頼 (新しい順)", {limit(200)}));
	out.push_back(read("desk", "get", "/v1/desk/requests/:id", "依頼 1 件と、そのカード", {in_path("id")}));
	out.push_back(write("desk", "submit", "POST", "/v1/desk/requests", "依頼窓口へ依頼を出す (外からの依頼として扱う)",
		{request_id("client_request_id"), body(text("body", 1, 16'000)), body_optional(choice("provider", {"claude", "codex"}))}));
	out.push_back(human("desk", "choose-project", "POST", "/v1/desk/requests/:id/project", "依頼の対象プロジェクトを選ぶ", {in_path("id"), body(text("project", 1, 100))}));
	out.push_back(human("desk", "retry", "POST", "/v1/desk/requests/:id/retry-launch", "台帳へ積み直す", {in_path("id")}));
	out.push_back(read("proposals", "list", "/v1/launch-proposals", "起動の提案の一覧",
		{query(choice("state", {"pending", "approved", "launched", "launch_failed", "dismissed", "expired", "site_pending"})), query(choice("kind", {"owner-task", "kaizen-fix", "agent-request"})), limit(500), query(integer("offset", 0, 1'000'000))}));
	out.push_back(human("proposals", "run", "POST", "/v1/launch-proposals/:id/run", "提案を承認して始める",
		{in_path("id"), body_optional(described(texts("stages", 1, 3, 40), "design・implement・refute から選ぶ。省くと全部")), body(choice("commander", {"claude", "neon"})), body_optional(text("note", 0, 2000)), body_optional(text("request_id", 1, 100))}));
	out.push_back(human("proposals", "dismiss", "POST", "/v1/launch-proposals/:id/dismiss", "提案を見送る", {in_path("id"), body_optional(text("reason", 0, 1000))}));
}

void add_prs(std::vector<Operation>& out) {
	const auto filters = [] { return std::vector<Input>{query(text("repo", 1, 300)), query(text("author", 1, 200))}; };
	out.push_back(read("prs", "queue", "/v1/prs", "PR の列と、次にすること", filters()));
	out.push_back(read("prs", "records", "/v1/prs/list", "PR の記録",
		{query(text("state", 1, 100)), query(text("repo", 1, 300)), query(text("author", 1, 200)), limit(500)}));
	out.push_back(read("prs", "local", "/v1/prs/revisor", "Revisor の審査の様子", {query(text("repository", 1, 300))}));
	out.push_back(write("prs", "submit", "POST", "/v1/prs/local/direct", "枝を Revisor の審査へ出す",
		{body(described(text("repo_path", 1, 1000), "Cc の機械の中の作業フォルダ")), body_optional(text("branch", 1, 300)), body_optional(text("pr_content", 1, 100'000))}));
	out.push_back(human("prs", "merge", "POST", "/v1/prs/local/:id/merge", "審査の済んだ PR をマージする", {in_path("id")}));
	out.push_back(human("prs", "close", "POST", "/v1/prs/local/:id/close", "PR を取り下げる", {in_path("id"), body_optional(text("reason", 0, 2000))}));
	out.push_back(read("testing", "list", "/v1/testing", "動作確認の宣言"));
	out.push_back(write("testing", "claim", "POST", "/v1/testing/claim", "このサービスで動作確認中だと宣言する",
		{body(described(text("session_id", 1, 200), "宣言する側の名前")), body(text("service", 1, 64)), body_optional(text("branch", 0, 200)), body_optional(text("note", 0, 500))}));
	out.push_back(write("testing", "release", "POST", "/v1/testing/release", "宣言を解く。service を省くと全部", {body(text("session_id", 1, 200)), body_optional(text("service", 1, 64))}));
	out.push_back(read("confirms", "list", "/v1/confirm", "人の確認を待っている物"));
	for (const auto& [verb, summary] : {std::pair{"start", "確認を始める"}, std::pair{"ok", "確認の結果を OK にする"}, std::pair{"ng", "確認の結果を NG にする"}}) {
		out.push_back(human("confirms", verb, "POST", (std::string("/v1/confirm/") + verb).c_str(), summary,
			{body(text("service", 1, 64)), body_optional(text("session_id", 0, 120)), body_optional(text("reason", 0, 500))}));
	}
	out.push_back(read("issues", "list", "/v1/github/issue-runs", "GitHub の Issue から始めた作業", {query(text("status", 1, 200)), limit(500)}));
	out.push_back(human("issues", "approve", "POST", "/v1/github/issue-runs/:id/approve", "Issue の作業を承認する", {in_path("id")}));
	out.push_back(human("issues", "reject", "POST", "/v1/github/issue-runs/:id/reject", "Issue の作業を却下する", {in_path("id"), body(text("reason", 1, 2000))}));
	out.push_back(human("issues", "retry", "POST", "/v1/github/issue-runs/:id/retry", "Issue の作業をやり直す", {in_path("id")}));
}

void add_auto_loop(std::vector<Operation>& out) {
	out.push_back(read("auto-loop", "status", "/v1/admin/auto-loop", "各自の Nexus が回すオートループの状況 (スイッチ・件数・止まっている理由・誰がどの作業を持っているか)"));
	out.push_back(read("auto-loop", "mine", "/v1/nexus/loop", "自分の Nexus のオートループの状況と、持っている作業"));
	out.push_back(human("auto-loop", "release", "POST", "/v1/admin/auto-loop/claims/release", "結果の分からない作業を空けて、ほかの Nexus が取れるようにする", {body(text("site_id", 1, 200)), body(text("claim_id", 1, 200))}));
}

//登録と起動先の本文は大きいので、CLI には出さない (口へ直に送る)。ここには、見る物と、人がその場で決める物だけ
void add_session_runs(std::vector<Operation>& out) {
	out.push_back(read("session-runs", "status", "/v1/admin/session-runs", "クラウドのセッションで 1 回だけ動かす台帳 (世代・起動先・登録したワークフロー・最近の要求と理由)"));
	out.push_back(read("session-runs", "workers", "/v1/admin/worker-tokens", "公開の道でつなぐワーカーの一覧 (名前・任せた拠点・トークンを出した人と期限・最後に使った時刻・つながっているか)"));
	out.push_back(web_only(read("session-runs", "answer", "/v1/admin/session-runs/requests/:id/answer", "頼んだ仕事の答えの文 (残っている物だけ)", {in_path("id")}), "人が画面で読む物。書かれた指示に、別の AI を従わせない"));
	constexpr const char* kSignedIn = "Cernere でログインした管理者の画面からだけ。端末からは concordia-cli worker-token で頼み、画面で許す";
	out.push_back(web_only(human("session-runs", "issue-worker-token", "POST", "/v1/admin/worker-tokens", "ワーカーのトークンを出す"), kSignedIn));
	out.push_back(web_only(human("session-runs", "rotate-worker-token", "POST", "/v1/admin/worker-tokens/:worker/rotate", "ワーカーのトークンを入れ替える。前の物は 1 時間だけ残る", {in_path("worker", 64)}), kSignedIn));
	out.push_back(web_only(human("session-runs", "revoke-worker-token", "POST", "/v1/admin/worker-tokens/:worker/revoke", "ワーカーのトークンを取り消す。つながっていれば、すぐ切る", {in_path("worker", 64)}), kSignedIn));
	out.push_back(web_only(human("session-runs", "revoke-worker-tokens-issued-by", "POST", "/v1/admin/worker-tokens/revoke-issued-by", "ある人が出したワーカーのトークンを全部取り消す"), kSignedIn));
	out.push_back(human("session-runs", "set-workflow", "POST", "/v1/admin/session-runs/workflows/:id/state", "登録したワークフローを動かす・止める", {in_path("id", 64), body(flag("enabled"))}));
	out.push_back(human("session-runs", "set-target", "POST", "/v1/admin/session-runs/targets/:id/state", "起動先を、鍵の値を LLM に見せずに渡せると確かめた・取り消す", {in_path("id", 64), body(flag("verified"))}));
	out.push_back(human("session-runs", "resolve", "POST", "/v1/admin/session-runs/requests/:id/resolve", "結果の分からない要求の結論を書く",
		{in_path("id"), body(choice("conclusion", {"succeeded", "failed", "not_started"}))}));
	out.push_back(human("session-runs", "restored", "POST", "/v1/admin/session-runs/ledger/restored", "DB を前の控えに戻したと届ける。台帳は止まる"));
	out.push_back(human("session-runs", "resume", "POST", "/v1/admin/session-runs/ledger/resume", "DB を戻した後の照合が済んだので、台帳を再開する"));
}

//頼むのは、本文が大きいので CLI には出さない (口へ直に送る)
void add_review_relay(std::vector<Operation>& out) {
	out.push_back(read("review-relay", "states", "/v1/admin/service-states", "各環境のワーカーが送った、離れた所の Revisor などの状態の写し (そろっているか・いつ見た物か・中身)"));
	out.push_back(read("review-relay", "list", "/v1/admin/review-orders", "離れた所の Revisor への審査の頼みと、その結果の一覧"));
	out.push_back(read("review-relay", "get", "/v1/admin/review-orders/:id", "審査の頼み 1 件", {in_path("id")}));
}

void add_loops(std::vector<Operation>& out) {
	out.push_back(read("loops", "list", "/v1/loops", "ワークフローのループの一覧。今の段・何周めか・だれの番か。counts は段ごとの件数だけ", {query(choice("view", {"items", "counts"})), query(text("workflow", 1, 40))}));
	out.push_back(read("loops", "show", "/v1/loops/:workflow/:key", "1 件のループの、前の周と段の移り", {in_path("workflow", 40), in_path("key", 500)}));
}

void add_projects(std::vector<Operation>& out) {
	out.push_back(read("projects", "list", "/v1/project-codes", "プロジェクトのコードの一覧"));
	out.push_back(read("projects", "origin", "/v1/project-codes/:code/origin", "コードの登録元", {in_path("code", 64)}));
	out.push_back(read("projects", "gen5", "/v1/gen5/projects/:code/status", "Gen5 の 8 ステップの進み具合", {in_path("code", 64)}));
	out.push_back(read("services", "list", "/v1/service-status", "サービスの稼働"));
	out.push_back(read("services", "versions", "/v1/service-versions", "サービスの版", {{Where::Query, text("service", 1, 64)}}));
	out.push_back(read("services", "hub", "/v1/hub/services", "Hub の表 (各サービスの用件)"));
	out.push_back(read("services", "health", "/v1/health", "Cc が動いているか"));
	out.push_back(read("services", "discord", "/v1/discord/relay-health", "Discord への配達の状態"));
	out.push_back(read("teams", "list", "/v1/teams", "チームの一覧", {query(text("subsidiary_id", 1, 100))}));
	out.push_back(read("teams", "departments", "/v1/departments", "部署の一覧", {query(choice("include_archived", {"1"}))}));
	out.push_back(read("teams", "staff", "/v1/staff", "社員名簿", {query(choice("platform", {"discord", "slack"}))}));
	out.push_back(read("sprints", "list", "/v1/control/sprints", "スプリントの今の様子 (正本は Actio)"));
	out.push_back(read("taskflow", "overview", "/v1/taskflow/overview", "タスクの一覧 (Actio の写し)"));
	out.push_back(read("taskflow", "triage", "/v1/admin/taskflow-triage", "棚卸しの 1 日分", {query(text("date", 10, 10))}));
}

void add_records(std::vector<Operation>& out) {
	out.push_back(read("usage", "overview", "/v1/cost/overview", "今日と直近 7 日の使用量"));
	out.push_back(read("usage", "report", "/v1/nexus/usage", "使用量の集計 (期間・プロジェクト・契約・拠点ごと)", {query(choice("unit", {"day", "week"})), query(integer("days", 1, 366))}));
	out.push_back(read("events", "list", "/v1/event-feed", "出来事の一覧 (走行の始まりと終わり・PR のマージ・サービスの停止と復帰・カード・ループの段・AI の制止)。after に前の cursor を渡すと、その後の分だけ",
		{query(text("after", 1, 60)), limit(200)}));
	out.push_back(read("hooks", "list", "/v1/harness/audit", "フックの記録",
		{query(text("session_id", 1, 200)), query(choice("decision", {"allow", "deny", "warn"})), query(choice("event", {"inject", "gate", "block", "start_prompt", "override"})), limit(1000)}));
	out.push_back(read("goals", "list", "/v1/daily-goals", "デイリーゴール", {query(text("date", 10, 10))}));
	out.push_back(read("goals", "get", "/v1/daily-goals/:id", "デイリーゴール 1 件", {in_path("id")}));
	out.push_back(read("cases", "list", "/v1/director/cases", "Director の案件と状態", {query(text("team_id", 1, 200)), limit(200)}));
	out.push_back(read("cases", "get", "/v1/director/cases/:id", "案件 1 件の工程と判断", {in_path("id")}));
	out.push_back(write("cases", "create", "POST", "/v1/director/cases", "案件を記録する。steps は [{kind, title, …}]",
		{body(text("title", 1, 200)), body(text("goal", 1, 4000)), body(text("project", 1, 200)), body_optional(text("team_id", 1, 200)), body(json_value("steps"))}));
	out.push_back(write("cases", "update-step", "PATCH", "/v1/director/cases/:id/steps/:step", "工程の状態と引き継ぎを書く",
		{in_path("id"), in_path("step"), body_optional(choice("status", {"pending", "active", "blocked", "completed", "cancelled"})), body_optional(text("handoff_note", 1, 4000))}));
	out.push_back(human("cases", "decide-plan", "POST", "/v1/director/cases/:id/plan/action", "設計を承認・差し戻し・破棄する",
		{in_path("id"), body(choice("action", {"approve", "revise", "discard"})), body(integer("version", 1, 1'000'000)), body_optional(text("instruction", 1, 8000))}));
	out.push_back(read("jobs", "list", "/v1/admin/cron-jobs", "定時ジョブ"));
	out.push_back(read("knowledge", "articles", "/v1/knowledge-flow/articles", "取り込んだ記事と評価"));
	for (const auto& [verb, summary] : {std::pair{"adopt", "記事を採用する"}, std::pair{"skip", "記事を見送る"}, std::pair{"skill", "記事をスキルにする"}, std::pair{"retry", "記事の処理をやり直す"}}) {
		out.push_back(human("knowledge", verb, "POST", (std::string("/v1/knowledge-flow/articles/:id/") + verb).c_str(), summary, {in_path("id", 20)}));
	}
}

void add_dictionary(std::vector<Operation>& out) {
	out.push_back(read("dictionary", "list", "/v1/dictionary", "組織の辞書 (スキル・Hook・道具・差し込みの文・設定・テンプレート・ルール)",
		{query(choice("kind", {"hook", "inject", "rule", "setting", "skill", "template", "tool"})), query(choice("include_removed", {"1"}))}));
	out.push_back(read("dictionary", "get", "/v1/dictionary/:kind/:name", "辞書の 1 件の中身と版の履歴", {in_path("kind", 20), in_path("name", 200)}));
	out.push_back(read("dictionary", "installs", "/v1/dictionary/installs", "誰がどの版を入れているか", {query(text("site_id", 1, 64)), query(text("kind", 1, 20)), query(text("name", 1, 200))}));
	out.push_back(human("dictionary", "put", "PUT", "/v1/dictionary/:kind/:name", "辞書の新しい版を積む",
		{in_path("kind", 20), in_path("name", 200), body(text("content", 1, 200'000)), body(integer("expected_version", 0, 1'000'000)), body_optional(text("title", 1, 200)),
			body_optional(text("summary", 0, 1000)), body_optional(text("note", 0, 500))}));
	out.push_back(human("dictionary", "restore", "POST", "/v1/dictionary/:kind/:name/restore", "前の版へ戻す",
		{in_path("kind", 20), in_path("name", 200), body(integer("version", 1, 1'000'000)), body(integer("expected_version", 0, 1'000'000)), body_optional(text("note", 0, 500))}));
	out.push_back(read("changes", "list", "/v1/dictionary-proposals", "辞書の更新の提案",
		{query(choice("state", {"pending", "accepted", "rejected", "all"})), query(choice("kind", {"skill", "memory", "rule", "inject"})), limit(500)}));
	out.push_back(read("changes", "get", "/v1/dictionary-proposals/:id", "提案の中身と、今の辞書との差分", {in_path("id")}));
	out.push_back(human("changes", "accept", "POST", "/v1/dictionary-proposals/:id/accept", "提案を採用する", {in_path("id"), actor(), body_optional(text("note", 1, 2000))}));
	out.push_back(human("changes", "reject", "POST", "/v1/dictionary-proposals/:id/reject", "提案を却下する", {in_path("id"), actor(), body(text("reason", 1, 2000))}));
	out.push_back(read("rules", "list", "/v1/harness-rules", "共通ルール"));
}

//個人の画面の登録と承認 (custom_frontend/screens)。公開ホストで Cernere にログインした人が、画面から押した時だけ通る
void add_fronts(std::vector<Operation>& out) {
	constexpr const char* kScreen = "Cernere でログインした管理者の画面からだけ";
	out.push_back(web_only(read("fronts", "list", "/v1/admin/fronts", "個人の画面の登録・接続・下書きと、資格を持つ人"), kScreen));
	out.push_back(web_only(human("fronts", "register", "POST", "/v1/admin/fronts", "個人の画面を登録する。承認待ちになる",
		{body(text("name", 1, 60)), body(choice("kind", {"artifact", "site", "relay"})), body(texts("grants", 1, 100, 60)), body_optional(text("origin", 1, 300)), body_optional(text("redirect", 1, 600)),
			body_optional(described(flag("shared"), "ほかの owner と admin も使えるようにする"))}), kScreen));
	for (const auto& [verb, summary] : {std::pair{"approve", "登録された画面を承認する"}, std::pair{"stop", "画面を止め、接続を全部切る"}, std::pair{"key", "サーバ側のある画面の鍵を作り直す。平文はこの答えにだけ出る"}}) {
		out.push_back(web_only(human("fronts", verb, "POST", (std::string("/v1/admin/fronts/:id/") + verb).c_str(), summary, {in_path("id", 100)}), kScreen));
	}
	out.push_back(web_only(human("fronts", "revoke-person", "POST", "/v1/admin/fronts/people/revoke", "人の資格を全部取り消し、接続も切る", {body(text("user", 1, 200))}), kScreen));
	out.push_back(web_only(human("connections", "disconnect", "POST", "/v1/admin/fronts/connections/:id/disconnect", "個人の画面の接続を 1 つ切る", {in_path("id", 100)}), kScreen));
	out.push_back(web_only(human("drafts", "adopt", "POST", "/v1/admin/fronts/drafts/:id/adopt", "個人の画面から出たワークフローの下書きを、新しい版として保存する", {in_path("id", 100)}), kScreen));
	out.push_back(web_only(human("drafts", "decline", "POST", "/v1/admin/fronts/drafts/:id/decline", "下書きを見送る", {in_path("id", 100)}), kScreen));
}

void add_settings(std::vector<Operation>& out) {
	out.push_back(read("settings", "list", "/v1/admin/settings", "設定の全項目と出所。秘密は、あるかどうかだけ"));
	out.push_back(read("settings", "state", "/v1/admin/state", "運転の設定のまとめ"));
	out.push_back(human("settings", "set", "PUT", "/v1/admin/settings", "設定を変える。updates は {キー: 値}", {body(json_value("updates"))}));
	out.push_back(human("budget", "org", "GET", "/v1/admin/budgets/org", "Cc の AI の予算と使った分 (組織)"));
	out.push_back(human("budget", "self", "GET", "/v1/admin/budgets/self", "Cc の AI の予算と使った分 (Cc 自身)"));
	out.push_back(human("budget", "stop", "PUT", "/v1/admin/budgets/stop", "Cc の AI を止める・動かす", {body(flag("stopped")), body_optional(text("reason", 0, 500))}));
	out.push_back(write("notices", "send", "POST", "/v1/notices", "人への知らせを管制のチャンネルへ出す。同じ notice_id は 1 回だけ届く",
		{body(described(text("notice_id", 1, 200), "送る側で決める、知らせごとに違う ID。送り直しには同じ値を使う")), body(text("text", 1, 1800))}));
	out.push_back(human("clients", "list", "GET", "/v1/admin/interface-clients", "クライアントの鍵の一覧"));
	out.push_back(human("clients", "create", "POST", "/v1/admin/interface-clients", "クライアントの鍵を作る。平文はこの答えにだけ出る",
		{body(text("name", 1, 60)), body(texts("grants", 1, 100, 60)), body_optional(text("owner_user_id", 1, 200))}));
	out.push_back(human("clients", "revoke", "POST", "/v1/admin/interface-clients/:id/revoke", "クライアントの鍵を失効させる", {in_path("id")}));
	out.push_back(human("clients", "calls", "GET", "/v1/admin/interface-clients/calls", "鍵で書いた操作の記録", {limit(500)}));
}

} // namespace

const std::vector<Operation>& catalog() {
	static const auto kCatalog = [] {
		std::vector<Operation> out;
		add_cards(out);
		add_work(out);
		add_desk(out);
		add_prs(out);
		add_auto_loop(out);
		add_session_runs(out);
		add_review_relay(out);
		add_loops(out);
		add_projects(out);
		add_records(out);
		add_dictionary(out);
		add_fronts(out);
		add_settings(out);
		return out;
	}();
	return kCatalog;
}

} // namespace concordia::interfaces
