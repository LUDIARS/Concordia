// Domain: service-chain
// サービス間の通信 (AIFormat protocol/service-transport.md) の設定。CONCORDIA_SERVICE_LINK=1 のときだけ読む。
//   CONCORDIA_SERVICE_LINK                  1 で開く。0・未設定は閉じたまま (今の HTTP の口だけを使う)。ほかの値は起動しない
//   CONCORDIA_SERVICE_LINK_KEY              必須。Concordia の秘密鍵 (Ed25519 の PEM)。秘匿値。読んだら環境から消す
//   CONCORDIA_SERVICE_LINK_TENANT           必須。要求の ctx.tenant に入れる Id
//   CONCORDIA_SERVICE_LINK_PROJECT          任意。要求の ctx.project に入れる Id。既定は concordia
//   CONCORDIA_SERVICE_LINK_CERNERE_KEYS     必須。Cernere の公開鍵の SHA-256 (小文字の hex)。カンマで 2 つまで (鍵を替える間だけ 2 つ)
//   CONCORDIA_SERVICE_LINK_CERNERE_URL      任意。別の PC に居るときだけ書く (wss://…)。同じ PC に居れば使わない
//   CONCORDIA_SERVICE_LINK_EXCUBITOR_URL    任意。同じく Excubitor の居場所
//   CONCORDIA_SERVICE_LINK_REVISOR          任意。1 なら、マージ・提出・審査のやり直しもこの通信で Revisor に頼む。0・未設定は今の HTTP の口のまま
//   CONCORDIA_SERVICE_LINK_REVISOR_URL      任意。Revisor が別の PC に居るときの居場所
//   CONCORDIA_SERVICE_LINK_ACTIO            任意。1 なら、PC の持ち主としてのタスクの読み書きもこの通信で Actio に頼む (actio_link.hpp)。0・未設定は今の HTTP の口のまま
//   CONCORDIA_SERVICE_LINK_MEMORIA          任意。1 なら、日のまとめと記事の登録もこの通信で同じ PC の Memoria に頼む (memoria_link.hpp)。0・未設定は今の HTTP の口のまま
//   CONCORDIA_SERVICE_LINK_DELEGATION       任意。1 なら、同じ PC のほかのサービスから委託を受ける (delegation_service.hpp)。0・未設定は待ち受けない
//   CONCORDIA_CERNERE_CLIENT_ID、CONCORDIA_CERNERE_CLIENT_SECRET   必須。Cernere とのセッションを開く (公開ホストの SSO と同じ物)
// 証明書は持たない。起動のたびに、この鍵から自分で作る。相手 (Excubitor・Revisor) の鍵は書かない。Cernere から受け取る一覧で確かめる (service_link.hpp)。
#pragma once
#include "config/env.hpp"

#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::chain {

//相手の居場所
struct PeerPlace {
	std::string url;	//空なら同じ PC だけ
	std::string local_name;	//同じ PC での名前。空ならサービスの名前 (試験を並べて動かすときだけ替える。env には無い)
};

struct LinkConfig {
	std::string private_key_pem;	//秘匿値
	std::string client_id;
	std::string client_secret;	//秘匿値
	std::string tenant;
	std::string project = "concordia";
	std::vector<std::string> cernere_keys;
	PeerPlace cernere;
	PeerPlace excubitor;
	std::optional<PeerPlace> revisor;	//頼まないなら空
	std::optional<PeerPlace> actio;	//頼まないなら空。Actio は同じ PC からだけ受けるので、env に居場所は無い
	PeerPlace genius;	//同じく同じ PC だけ
	std::optional<PeerPlace> memoria;	//頼まないなら空。同じ PC の Memoria だけ
	bool delegation = false;	//委託を受ける
	bool compute = false;	//AWS、Colab、Revisor のビルドを Excubitor に頼む。同じ PC の Excubitor だけ
	std::string own_local_name;	//待ち受ける名前。空なら concordia (試験だけが替える。env には無い)
};

//env から秘密を取り出して消す口 (config::take_secret_env)
using SecretReader = std::function<std::optional<std::string>(std::string_view name)>;

//閉じていれば nullopt。守れないときは理由 (秘密の値は載せない)
std::expected<std::optional<LinkConfig>, std::string> read_link_config(const config::Env& env, const SecretReader& take_secret);

} // namespace concordia::chain
