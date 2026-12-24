// Domain: observability
// Excubitor (サービス監視・起動制御、既定 127.0.0.1:17332) の読み取り (TS 版 src/excubitor/client.ts の写し)。
// 読むのはサービスの一覧・1 件・liveness・topology。起動・停止・再起動 (control) は動作確認 (P7f、release/) と /ex-run・/ex-reboot が使う。
// プロセスの写しは写していない (使うデプロイと一緒に P7g で足す)。
// Cc は自分でサービスを起動しない。起動・停止・再起動は必ず Excubitor 経由で、catalog に登録済みのサービスだけを対象にする。
// Gen5 の源 (gen5/excubitor_services) もこの読み取りを使う。死活の表 (service_status/client) は別の口 (mesh・peers) を読む。
// 要求には x-excubitor-actor (Excubitor が audit_log に残す名前) と、TS 版と同じ x-concordia-actor を付ける。リダイレクトは失敗にする。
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

//TS 版 ServiceAction
enum class ServiceAction { start, stop, restart };
const char* service_action_name(ServiceAction action);

//POST /api/v1/services/:code/control の答え。Excubitor が ok:false を返しても投げない (502・503 で返る失敗も、本文が読めれば結果として返す)
struct ControlResult {
	bool ok = false;	//ok が true のときだけ
	std::optional<std::string> stderr_text;	//文字列のときだけ
	lapilli::Json body = lapilli::Json::object();
};

//TS 版 discord/excubitor-project-cache.ts の ExcubitorComponentLite / ExcubitorProjectLite
struct ProjectComponent {
	std::string code;
	std::string name;
	std::string project_code;
	std::optional<std::string> component;
	std::optional<std::string> runtime;
	std::optional<std::string> state;
	bool disabled = false;
	bool monitor_only = false;
};

struct Project {
	std::string project_code;
	std::string project_name;
	std::vector<ProjectComponent> components;
};

//GET /api/v1/projects の本体 → 一覧 (TS 版 normalizeProject。project_code の無い行・code の無い部品は捨てる)
std::vector<Project> parse_projects(const lapilli::Json& body);

//JSON の 1 件 → Service。code が文字列でなければ throw (Gen5 の源と同じ)
Service parse_service(const lapilli::Json& item);
//GET /api/v1/services の本体 → 一覧。services が無い・null は空 (TS: body.services ?? [])、形が違えば throw
std::vector<Service> parse_services(const std::string& body);
std::vector<Service> parse_services(const lapilli::Json& body);

//1 回の HTTP。届かなければ lapilli::http::FetchError を投げる (テストで差し替える)
using Fetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;

inline constexpr std::int64_t kDefaultTimeoutMs = 120000;
//起動と再起動は、Excubitor の側のビルド (上限 30 分) が終わるまで答えない。それより先に諦めない
inline constexpr std::int64_t kControlTimeoutMs = 2400000;
//起動・停止・再起動の始まり方 (concordia:<by>:<entry>)。by と entry の語は AIFormat の Execute の origin と同じで、人の名前は入れない
inline constexpr const char* kConfirmEntry = "concordia:person:confirm";
inline constexpr const char* kExRunEntry = "concordia:person:ex-run";
inline constexpr const char* kExRebootEntry = "concordia:person:ex-reboot";
inline constexpr const char* kCheckoutDeployEntry = "concordia:service:checkout-deploy";

//liveness の履歴の 1 点
struct LivenessSample {
	std::int64_t at_ms = 0;	//読めなければ 0
	bool ok = false;
};

class ExcubitorClient {
public:
	explicit ExcubitorClient(std::string base_url, std::int64_t timeout_ms = kDefaultTimeoutMs, Fetch fetch = {});

	//届かない・2xx 以外・形が違えば ExcubitorError
	std::vector<Service> list_services() const;
	//404 は nullopt (TS 版 ExcubitorNotFound → null)。それ以外の失敗は ExcubitorError
	std::optional<Service> find_service(const std::string& code, std::optional<std::int64_t> timeout_ms = std::nullopt) const;
	//直近の liveness (series の最後)。履歴が空なら nullopt。失敗は ExcubitorError
	std::optional<LivenessSample> last_liveness(const std::string& code, int window_min = 5) const;
	//last_liveness の ok だけ
	std::optional<bool> is_alive(const std::string& code, int window_min = 5) const;
	//GET /api/v1/topology の env[key] (無ければ nullopt)。失敗は ExcubitorError
	std::optional<std::string> topology_value(const std::string& key, std::int64_t timeout_ms) const;
	//起動・停止・再起動。Excubitor が失敗と答えたら ok:false。答えが読めない (届かない・時間切れ・404・ほかの status・JSON でない) なら ExcubitorError
	//actor は上の始まり方
	ControlResult control(const std::string& code, ServiceAction action, const std::string& actor, std::int64_t timeout_ms = kControlTimeoutMs) const;
	//1 回の HTTP をそのまま返す (/ex-run・/ex-reboot は TS 版で自前の fetch を使うので同じ形で送る)。
	//届かなければ lapilli::http::FetchError
	lapilli::http::ClientResponse send(const std::string& method, const std::string& path, const std::optional<lapilli::Json>& body,
		const std::string& actor, std::int64_t timeout_ms) const;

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
