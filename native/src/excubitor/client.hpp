// Excubitor (サービス監視・起動制御、既定 127.0.0.1:17332) の読み取り (TS 版 src/excubitor/client.ts の写し)。
// 読むのはサービスの一覧・1 件・liveness・topology だけで、起動・停止・再起動 (control) とプロセスの写しは写していない
// (起動の制御を使う動作確認・デプロイと一緒に P7f / P7g で足す)。
// Gen5 の源 (gen5/excubitor_services) もこの読み取りを使う。死活の表 (service_status/client) は別の口 (mesh・peers) を読む。
// 要求には TS 版と同じく x-concordia-actor: concordia を付ける (Excubitor の audit_log に誰が読んだかを残す)。リダイレクトは失敗にする。
#pragma once
#include <lapilli/http/client.hpp>
#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::excubitor {

//サービスの 1 件 (TS 版 ExcubitorService)。ポートは 1〜65535 の整数のときだけ持つ (TS 版 service-port.ts の valid)
struct Service {
	std::string code;
	std::optional<std::string> name;	//文字列のときだけ
	//TS: String(state)。文字列以外は JSON の書き方のまま
	std::string state;
	//top-level の port (実行時の観測値)。サービスが動いていても無いことがある
	std::optional<int> port;
	//catalog_snapshot が object か
	bool has_catalog = false;
	//catalog_snapshot に port の鍵があるか (null でも鍵があれば true。TS 版の `!== undefined`)
	bool catalog_port_declared = false;
	//catalog_snapshot.port (宣言された正本)
	std::optional<int> catalog_port;
	std::optional<std::string> catalog_cwd;
};

class ExcubitorError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

//JSON の 1 件 → Service。code が文字列でなければ throw (Gen5 の源と同じ)
Service parse_service(const lapilli::Json& item);
//GET /api/v1/services の本体 → 一覧。services が無い・null は空 (TS: body.services ?? [])、形が違えば throw
std::vector<Service> parse_services(const std::string& body);
std::vector<Service> parse_services(const lapilli::Json& body);

//1 回の HTTP。届かなければ lapilli::http::FetchError を投げる (テストで差し替える)
using Fetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;

inline constexpr std::int64_t kDefaultTimeoutMs = 120000;

class ExcubitorClient {
public:
	explicit ExcubitorClient(std::string base_url, std::int64_t timeout_ms = kDefaultTimeoutMs, Fetch fetch = {});

	//届かない・2xx 以外・形が違えば ExcubitorError
	std::vector<Service> list_services() const;
	//404 は nullopt (TS 版 ExcubitorNotFound → null)。それ以外の失敗は ExcubitorError
	std::optional<Service> find_service(const std::string& code, std::optional<std::int64_t> timeout_ms = std::nullopt) const;
	//直近の liveness (series の最後の ok == 1)。履歴が空なら nullopt。失敗は ExcubitorError
	std::optional<bool> is_alive(const std::string& code, int window_min = 5) const;
	//GET /api/v1/topology の env[key] (無ければ nullopt)。失敗は ExcubitorError
	std::optional<std::string> topology_value(const std::string& key, std::int64_t timeout_ms) const;

	[[nodiscard]] const std::string& base_url() const noexcept { return base_url_; }

private:
	lapilli::Json get_json(const std::string& path, std::int64_t timeout_ms, bool* not_found) const;

	std::string base_url_;
	std::int64_t timeout_ms_;
	Fetch fetch_;
};

//CONCORDIA_EXCUBITOR_URL → EXCUBITOR_URL → http://127.0.0.1:17332 (前後の空白と末尾の / を落とす)
std::string excubitor_base_url(const std::function<std::optional<std::string>(const char*)>& env);

} // namespace concordia::excubitor
