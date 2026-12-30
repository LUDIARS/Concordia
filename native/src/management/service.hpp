// Domain: management
// CDGD のマネジメントの use case と保存 (TS 版 src/management/{service,repository,status-snapshot}.ts。計画の決定 63、P9)。
// 誰が呼んでよいかは HTTP の口が分ける。ここは「任務の範囲で受けてよいか」「状態をどう進めるか」を決めて保存する。
//   - 任務・変更・判断・依頼・処理済み位置は Cc が持つ。表は TS 版と同じ形で、無ければ作る
//   - 冪等の鍵 (event_key・decision_key・request_key) は 1 件。依頼は revision の照合で進める
//   - 任務のトークンは sha256 だけを持ち、平文は作成と回転の応答でだけ返す
// Thread-safety: thread-safe (org::Store が守る)
#pragma once
#include "management/domain.hpp"
#include "org/store.hpp"

#include <concepts>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::management {

void ensure_schema(lapilli::sqlite::Database& db);

struct ServicePorts {
	std::function<std::int64_t()> now;
	std::function<std::string()> new_id;	//uuid
	std::function<std::string()> new_token;
	//任務の対象のプロジェクトで動いているセッション ({id, project, branch, current_task}。参考)
	std::function<Json(const std::vector<std::string>& projects)> live_sessions;
	std::function<bool(const std::string& id)> department_exists;
};

struct Created {
	Json row;
	bool created = false;
};
struct IssuedMission {
	Json mission;	//公開の形
	std::string token;	//平文。この応答でだけ出す
};
//人へ見せる依頼 (依頼の行 + mission_name + actions)
using RequestCard = Json;

class Service {
public:
	Service(lapilli::sqlite::Database db, ServicePorts ports) : store_(std::move(db)), ports_(std::move(ports)) {}

	//任務
	std::vector<Json> missions();	//公開の形、新しい順
	IssuedMission create_mission(const Json& body);
	Json update_mission(const std::string& id, const Json& patch);
	Json set_mission_status(const std::string& id, const std::string& status);
	IssuedMission rotate_token(const std::string& id);
	Json authenticate(const std::optional<std::string>& token);	//任務の行 (token_hash 付き)

	//変更
	Created ingest_event(const Json& body);
	Json changes(const Json& mission, const std::optional<std::int64_t>& after, std::int64_t limit);
	Json context(const Json& mission);

	//判断・処理済み位置・依頼
	Created record_decision(const Json& mission, const Json& body);
	std::int64_t acknowledge(const Json& mission, const Json& body);
	Created submit_request(const Json& mission, const Json& body);
	Json get_request(const Json& mission, const std::string& key_or_id);
	Json evaluate_request(const Json& mission, const std::string& key, const Json& body);
	Json record_outcome(const std::string& id, const Json& body);
	Json human_action(const std::string& id, const std::string& action, const Json& body);

	//人へ見せるカード
	std::vector<RequestCard> deliveries(std::size_t limit = 20);
	Json record_delivery(const std::string& id, const Json& body);
	std::vector<RequestCard> request_cards(const std::optional<std::string>& mission_id, std::int64_t limit);
	std::vector<Json> waiting_human();	//管制カードの元

	//払い出し (management/dispatcher が使う)
	std::vector<Json> in_flight();	//launching・launch_unknown・dispatched
	//払い出せる一番古い依頼を launching にする。無い・遮断中なら nullopt。{request, mission}
	std::optional<Json> claim_next();
	//依頼を進めて記録を残す。ほかが先に動かしていれば nullopt
	std::optional<Json> advance(const Json& request, const Json& patch, const std::string& kind, const std::string& summary);
	void launch_failed(const Json& request, const std::string& error, const std::string& summary);

	//遮断器 (management/breaker)
	template <std::invocable<org::Tx&, std::int64_t> F>
	auto with_breaker(F&& run) {
		return store_.write([&](org::Tx& tx) { return std::forward<F>(run)(tx, ports_.now()); });
	}

private:
	Json read_mission(const Json& body);
	Json save_mission(const std::string& id, const std::string& sql, const std::vector<Json>& params);

	org::Store store_;
	ServicePorts ports_;
};

std::string hash_token(const std::string& token);
std::string new_token();	//ccm_ + 32 バイト

} // namespace concordia::management
