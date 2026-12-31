// Domain: execution-worker
// ワーカーの設定。初めの登録と復旧は、この PC の人が行う (spec/feature/execution-worker.md 第 4 章)。
//   CONCORDIA_WORKER_NAME                   必須。ワーカーの名前 (concordia_worker_…)
//   CONCORDIA_WORKER_ENDPOINT               必須。同じ PC の中の口。Unix ソケットの絶対パスか \\.\pipe\名前
//   CONCORDIA_WORKER_STATE_PATH             必須。控えのファイルの絶対パス
//   CONCORDIA_WORKER_CONTROL_URL            必須。管制の居場所。道は URL の形で決まる
//     https://…  公開の 443 (spec/feature/worker-gate.md)。CONCORDIA_WORKER_TOKEN も要る
//     wss://…    Tailscale の中の相互の証明書 (spec/feature/session-run-relay.md)。下の Cernere の設定も要る
//   CONCORDIA_WORKER_TOKEN                  管制が出したトークン。秘匿値。読んだら環境から消す。入れ替えは、値を替えて起動し直す
//   CONCORDIA_WORKER_EXCHANGE_CREDENTIAL    必須。この環境の起動先の、交換用の資格。秘匿値。読んだら環境から消す
//   CONCORDIA_WORKER_TARGET_CREDENTIALS     任意。結果を取り次ぐクラウドの起動先の資格。起動先=資格 を , でつなぐ。秘匿値。読んだら環境から消す
//  Tailscale の道だけ
//   CONCORDIA_SERVICE_LINK_KEY、CONCORDIA_CERNERE_CLIENT_ID・_SECRET、CONCORDIA_SERVICE_LINK_CERNERE_KEYS・_CERNERE_URL   chain/link_config.hpp と同じ
//  状態の報告 (どちらの道でも)
//   CONCORDIA_WORKER_STATE                  任意。1 なら、自分の様子と Nexus が申告した能力を管制へ送る。0・未設定は送らない
//   CONCORDIA_WORKER_REVISOR_URL            任意。同じ PC の Revisor の居場所 (http://127.0.0.1:番号)。書くと、その PR の状態も送る。CONCORDIA_WORKER_STATE=1 が要る
//   CONCORDIA_WORKER_REVISOR_TOKEN          任意。その Revisor の workflow token。書くと、管制に置かれた審査の頼みを Revisor に渡す (spec/feature/review-relay.md)。公開の道だけで、トークンを「審査の頼みも任せる」で出しておく。
//                                           秘匿値。読んだら環境から消す。管制へは送らない
//  管制の頼みで読む物 (worker/reads.hpp)。どれも公開の道だけで、トークンを「考える仕事も任せる」で出しておく。書いた物だけを読む
//   CONCORDIA_WORKER_GIT_ROOTS              任意。git の記録を読んでよいフォルダの絶対パス。いくつもあれば ; でつなぐ。その下の作業コピーだけを読む
//   CC_NOTION_TOKEN_TEAM_DISCUSSION         任意。議論の資料を読む Notion の連携トークン (読むだけの物)。秘匿値。読んだら環境から消す
//   CC_NOTION_TOKEN_KNOWLEDGE_FLOW          任意。ナレッジフローの記事を読む Notion の連携トークン。同じ扱い
//   CONCORDIA_WORKER_NOTION_API_BASE        試験だけ。Notion の代わりに読む http://127.0.0.1:番号
#pragma once
#include "chain/link_config.hpp"
#include "worker/gate_control.hpp"

#include <expected>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace concordia::worker {

//管制の頼みで読んでよい物。空なら読まない
struct ReadPlaces {
	std::vector<std::string> git_roots;
	std::string discussion_token;	//秘匿値
	std::string knowledge_token;	//秘匿値
	std::string notion_api;	//試験だけ。空なら本物
	[[nodiscard]] bool any() const { return !git_roots.empty() || !discussion_token.empty() || !knowledge_token.empty(); }
};

struct Config {
	//Tailscale の中の道
	struct Tailnet {
		chain::LinkConfig link;	//own_service がワーカーの名前
		chain::PeerPlace control;
	};
	std::string name;	//ワーカーの名前
	std::variant<GatePlace, Tailnet> route;
	std::string endpoint;
	std::string state_path;
	std::string exchange_credential;	//秘匿値
	std::map<std::string, std::string> target_credentials;	//秘匿値。起動先 → 資格
	bool report_state = false;
	std::string revisor_url;	//空なら読まない
	std::string revisor_token;	//秘匿値。空なら審査の頼みを受けない
	ReadPlaces reads;
	//控えに残す、適用した設定の印。秘密は入れない
	[[nodiscard]] std::string settings_hash() const;
};
//足りない・形が違うなら、名前で始まる理由。値は載せない
std::expected<Config, std::string> read_config(const config::Env& env, const chain::SecretReader& take_secret);
//公開の道のつなぎ先だけ (つながるかを確かめる側)。トークンは環境から消す
std::expected<GatePlace, std::string> read_gate_place(const config::Env& env, const chain::SecretReader& take_secret);
//口の場所だけ (様子を聞く側)
std::expected<std::string, std::string> read_endpoint(const config::Env& env);

} // namespace concordia::worker
