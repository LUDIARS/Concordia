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
//  状態の報告 (どちらの道でも)
//   CONCORDIA_WORKER_STATE                  任意。1 なら、自分の様子と Nexus が申告した能力を管制へ送る。0・未設定は送らない
//   CONCORDIA_WORKER_REVISOR                任意。1 なら、同じ PC の Revisor の PR の状態も送る。CONCORDIA_WORKER_STATE=1 と、下の Cernere の設定が要る
//   CONCORDIA_SERVICE_LINK_KEY、CONCORDIA_CERNERE_CLIENT_ID・_SECRET、CONCORDIA_SERVICE_LINK_CERNERE_KEYS・_CERNERE_URL   chain/link_config.hpp と同じ
#pragma once
#include "chain/link_config.hpp"
#include "worker/gate_control.hpp"

#include <expected>
#include <map>
#include <optional>
#include <string>
#include <variant>

namespace concordia::worker {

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
	bool report_revisor = false;
	std::optional<chain::LinkConfig> local_link;	//公開の道で、同じ PC のサービスを読む時だけ要る。Tailscale の道では、管制への接続と同じ物を使う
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
