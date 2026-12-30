// Domain: execution-worker
// ワーカーの設定。初めの登録と復旧は、この PC の人が行う (spec/feature/execution-worker.md 第 4 章)。
//   CONCORDIA_WORKER_NAME                   必須。Cernere の登録の名前 (concordia-worker-…)
//   CONCORDIA_WORKER_ENDPOINT               必須。同じ PC の中の口。Unix ソケットの絶対パスか \\.\pipe\名前
//   CONCORDIA_WORKER_STATE_PATH             必須。控えのファイルの絶対パス
//   CONCORDIA_WORKER_CONTROL_URL            必須。管制の居場所 (wss://…)
//   CONCORDIA_WORKER_EXCHANGE_CREDENTIAL    必須。この環境の起動先の、交換用の資格。秘匿値。読んだら環境から消す
//   CONCORDIA_SERVICE_LINK_KEY、CONCORDIA_CERNERE_CLIENT_ID・_SECRET、CONCORDIA_SERVICE_LINK_CERNERE_KEYS・_CERNERE_URL   chain/link_config.hpp と同じ
#pragma once
#include "chain/link_config.hpp"

#include <expected>
#include <string>

namespace concordia::worker {

struct Config {
	chain::LinkConfig link;	//own_service がワーカーの名前
	chain::PeerPlace control;
	std::string endpoint;
	std::string state_path;
	std::string exchange_credential;	//秘匿値
	//控えに残す、適用した設定の印。秘密は入れない
	[[nodiscard]] std::string settings_hash() const;
};
//足りない・形が違うなら、名前で始まる理由。値は載せない
std::expected<Config, std::string> read_config(const config::Env& env, const chain::SecretReader& take_secret);
//口の場所だけ (様子を聞く側)
std::expected<std::string, std::string> read_endpoint(const config::Env& env);

} // namespace concordia::worker
