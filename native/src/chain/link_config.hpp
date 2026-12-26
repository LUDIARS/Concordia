// Domain: service-chain
// サービス間の通信 (AIFormat protocol/service-transport.md) の設定。CONCORDIA_SERVICE_LINK=1 のときだけ読む。
//   CONCORDIA_SERVICE_LINK                  1 で開く。0・未設定は閉じたまま (今の HTTP の口だけを使う)。ほかの値は起動しない
//   CONCORDIA_SERVICE_LINK_KEY              必須。Concordia の秘密鍵 (PEM)。秘匿値。読んだら環境から消す
//   CONCORDIA_SERVICE_LINK_TENANT           必須。要求の ctx.tenant に入れる Id
//   CONCORDIA_SERVICE_LINK_PROJECT          任意。要求の ctx.project に入れる Id。既定は concordia
//   CERNERE_URL、CONCORDIA_CERNERE_CLIENT_ID、CONCORDIA_CERNERE_CLIENT_SECRET   必須。要求に付ける資格を Cernere から受け取る (公開ホストの SSO と同じ物)
//   CONCORDIA_SERVICE_LINK_EXCUBITOR_KEYS   必須。Excubitor の公開鍵の SHA-256 (小文字の hex)。カンマで 2 つまで (鍵を替える間だけ 2 つ)
//   CONCORDIA_SERVICE_LINK_EXCUBITOR_URL    任意。別の PC に居るときだけ書く (wss://…)。同じ PC に居れば使わない
// 証明書は持たない。起動のたびに、この鍵から自分で作る (identity.hpp)。相手は、証明書でなく公開鍵の指紋で確かめる。
#pragma once
#include "chain/service_token.hpp"
#include "config/env.hpp"

#include <expected>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace concordia::chain {

struct LinkConfig {
	std::string private_key_pem;	//秘匿値
	ServiceTokenConfig credentials;	//audience は使う所で決める
	std::string tenant;
	std::string project = "concordia";
	std::set<std::string> excubitor_keys;
	std::string excubitor_url;	//空なら同じ PC だけ
	std::string excubitor_local_name;	//同じ PC での名前。空なら excubitor (試験を並べて動かすときだけ替える。env には無い)
};

//env から秘密を取り出して消す口 (config::take_secret_env)
using SecretReader = std::function<std::optional<std::string>(std::string_view name)>;

//閉じていれば nullopt。守れないときは理由 (秘密の値は載せない)
std::expected<std::optional<LinkConfig>, std::string> read_link_config(const config::Env& env, const SecretReader& take_secret);

} // namespace concordia::chain
