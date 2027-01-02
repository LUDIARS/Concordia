// Domain: http-interface
// 操作の一覧のうち、Cc の画面だけが使う物 (審査・報告・クラウドの仕事)。処理と許可は /v1 の口が持つ。
#include "interfaces/catalog_parts.hpp"

namespace concordia::interfaces {

namespace {

//Actio の朝の棚卸しの確認。項目は 25 件ずつの頁 (taskflow/repository の kConfirmationPageSize)
void add_checksheet(std::vector<Operation>& out) {
	out.push_back(screen(read("checksheet", "get", "/v1/admin/taskflow-confirmations", "確認チェックシートの 1 日分 (プロジェクトごとの件数)", {query(text("date", 10, 10))})));
	out.push_back(screen(read("checksheet", "items", "/v1/admin/taskflow-confirmations/:date/projects/:project", "確認チェックシートの項目。25 件ずつで、page は 0 から",
		{in_path("date", 10), in_path("project", 16), query(text("page", 1, 15))})));
	out.push_back(screen(human("checksheet", "submit", "POST", "/v1/admin/taskflow-confirmations/:date/projects/:project", "確認の結果を送る。selections は [{taskId, revision, action, note}]",
		{in_path("date", 10), in_path("project", 16), body(json_value("selections"))})));
}

void add_sites(std::vector<Operation>& out) {
	out.push_back(screen(read("federation", "sites", "/v1/federation", "登録してある拠点と、つながっているか")));
	out.push_back(screen(human("federation", "add-site", "POST", "/v1/federation/sites", "拠点を登録し、トークンを出す。平文はこの答えにだけ出る", {body(text("site_id", 2, 64)), body_optional(text("name", 0, 200))})));
	out.push_back(screen(human("federation", "revoke-site", "POST", "/v1/federation/sites/:site_id/revoke", "拠点のトークンを失効させ、つながっていれば切る", {in_path("site_id", 64)})));
	out.push_back(screen(read("joins", "list", "/v1/admin/federation-joins", "拠点からの接続の申請と、認めた拠点。確認の番号は出ない")));
	out.push_back(screen(human("joins", "approve", "POST", "/v1/admin/federation-joins/:id/approve", "接続の申請を認める。申請した側に出ている番号を、人が入れる", {in_path("id", 100), body(text("code", 1, 12))})));
	out.push_back(screen(human("joins", "deny", "POST", "/v1/admin/federation-joins/:id/deny", "接続の申請を断る", {in_path("id", 100)})));
	out.push_back(screen(human("joins", "revoke", "POST", "/v1/admin/federation-joins/:id/revoke", "認めた拠点の資格を取り消し、接続も切る", {in_path("id", 100)})));
}

//端末からの頼み。出す・入れ替える・取り消す方は session-runs の行
void add_worker_tokens(std::vector<Operation>& out) {
	out.push_back(screen(read("worker-tokens", "request", "/v1/admin/worker-tokens/requests/:code", "端末からのトークンの頼みの中身", {in_path("code", 20)})));
	out.push_back(screen(human("worker-tokens", "approve-request", "POST", "/v1/admin/worker-tokens/requests/:code/approve", "端末からの頼みを許す。トークンは、頼んだ端末だけが受け取る", {in_path("code", 20)})));
	out.push_back(screen(human("worker-tokens", "decline-request", "POST", "/v1/admin/worker-tokens/requests/:code/decline", "端末からの頼みを断る", {in_path("code", 20)})));
}

} // namespace

void add_screens_review(std::vector<Operation>& out) {
	out.push_back(screen(read("usage", "timeseries", "/v1/cost/timeseries", "使用量の時系列。since は始まりの時刻 (秒)、bucket は 1 つの升の長さ (秒)",
		{query(integer("since", 0, 9'000'000'000'000)), query(integer("bucket", 1, 31'536'000))})));
	add_checksheet(out);
	add_sites(out);
	add_worker_tokens(out);
}

} // namespace concordia::interfaces
