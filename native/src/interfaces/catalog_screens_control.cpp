// Domain: http-interface
// 操作の一覧のうち、Cc の画面だけが使う物 (管制と走行)。処理と許可は /v1 の口が持つ。
#include "interfaces/catalog_parts.hpp"

namespace concordia::interfaces {

namespace {

//持ち主の端末の鍵と、動いている走行の進み具合
void add_control(std::vector<Operation>& out) {
	out.push_back(screen(read("sessions", "progress", "/v1/control/sessions", "動いている走行ごとの、様子と作業")));
	out.push_back(screen(human("desk", "submit-for", "POST", "/v1/desk/requests", "対象のプロジェクトを決めて、依頼窓口へ依頼を出す",
		{request_id("client_request_id"), body(text("body", 1, 16'000)), body(text("project", 1, 100)), body_optional(choice("provider", {"claude", "codex"}))})));
	out.push_back(screen(read("device-keys", "list", "/v1/owner-device-keys", "持ち主の端末の鍵の一覧。鍵の値は出ない")));
	out.push_back(screen(human("device-keys", "issue", "POST", "/v1/owner-device-keys", "持ち主の端末の鍵を作る。平文はこの答えにだけ出る", {body(text("name", 1, 80))})));
	out.push_back(screen(human("device-keys", "revoke", "POST", "/v1/owner-device-keys/:id/revoke", "端末の鍵を失効させる", {in_path("id", 100)})));
}

//運営エンジン (ana/surface/routes.cpp)。役割があるかは、どれも口の側が見る
void add_ana(std::vector<Operation>& out) {
	out.push_back(screen(read("ana", "runs", "/v1/ana/runs", "運営エンジンの実行の一覧。進行中の物は、件数の上限で落ちない", {limit(200)})));
	out.push_back(screen(read("ana", "run", "/v1/ana/runs/:id", "実行 1 件の工程・頼んだこと・判断・履歴", {in_path("id", 96)})));
	out.push_back(screen(read("ana", "reply", "/v1/ana/runs/:run/replies/:execution", "外のエージェントが返した文", {in_path("run", 96), in_path("execution")})));
	out.push_back(screen(read("ana", "decisions", "/v1/ana/decisions", "答えを待っている判断")));
	out.push_back(screen(read("ana", "services", "/v1/ana/services", "運営エンジンが頼める相手と、その機能")));
	out.push_back(screen(read("ana", "flows", "/v1/ana/flows", "動かせるフローと、始められない理由", {query(text("project", 1, 96))})));
	out.push_back(screen(read("ana", "metrics", "/v1/ana/metrics", "実行・依頼・判断の数", {query(integer("sinceHours", 1, 24 * 90))})));
	out.push_back(screen(read("ana", "board", "/v1/ana/control", "離れた機械から届いた、審査と子の様子")));
	out.push_back(screen(read("ana", "workflows", "/v1/ana/workflows", "画面で作ったワークフローの一覧と、自分ができること")));
	out.push_back(screen(read("ana", "workflow", "/v1/ana/workflows/:uid", "ワークフロー 1 件の版", {in_path("uid", 48)})));
	out.push_back(screen(human("ana", "answer", "POST", "/v1/ana/decisions/:id", "判断に答える",
		{in_path("id", 96), body(integer("rev", 1, 1'000'000'000)), body(choice("choice", {"allow", "deny", "hold", "request-cancel"}))})));
	for (const auto& [verb, summary] : {std::pair{"pause", "実行を一時停止する"}, std::pair{"resume", "一時停止した実行を再開する"}, std::pair{"recheck", "止まっている実行の条件を確かめ直す"}, std::pair{"reauthenticate", "始めた本人が認証し直したので続ける"},
			 std::pair{"cancel", "実行の取消を頼む。止まったと確かめられるまで取消にはならない"}}) {
		out.push_back(screen(human("ana", verb, "POST", (std::string("/v1/ana/runs/:id/") + verb).c_str(), summary, {in_path("id", 96)})));
	}
	out.push_back(screen(human("ana", "again", "POST", "/v1/ana/runs/:id/again", "終わった実行を、同じ版と同じ入力でもう一度始める", {in_path("id", 96), body(text("startKey", 1, 96))})));
	out.push_back(screen(human("ana", "start", "POST", "/v1/ana/runs", "フローを 1 件始める",
		{body(text("project", 1, 96)), body(text("flow", 1, 48)), body(text("startKey", 1, 96)), body_optional(text("flowDigest", 64, 64)), body_optional(text("title", 1, 80)), body_optional(text("entity", 1, 96))})));
	out.push_back(screen(human("ana", "activate", "POST", "/v1/ana/workflows/:uid/activate", "ワークフローの版を、動かせる版にする",
		{in_path("uid", 48), body(integer("rev", 1, 1'000'000'000)), body(text("digest", 64, 64))})));
	out.push_back(screen(human("ana", "stop", "POST", "/v1/ana/workflows/:uid/stop", "ワークフローの新しい実行を受けなくする。進行中の実行は続く", {in_path("uid", 48)})));
}

} // namespace

void add_screens_control(std::vector<Operation>& out) {
	add_control(out);
	add_ana(out);
}

} // namespace concordia::interfaces
