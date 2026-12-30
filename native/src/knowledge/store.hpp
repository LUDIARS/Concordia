// Domain: knowledge-flow
// ナレッジフローの台帳: 監視先・記事・受付・仕事・判断・採用文書・返信の予約 (TS 版 src/knowledge-flow/{slack-receipt,receipt-notification,article-ledger,
// thread-materials,watched-channels}.ts。計画の決定 71、P9-13)
//   - 表は TS 版と同じ形。段の結果を置く knowledge_flow_stages だけが C++ 版の物 (TS 版は保存先のファイルだった)
//   - 受付と受付の返信、採用の判断と文書と返信の予約は、それぞれ 1 つの書き込みにまとめる
//   - 記事の状態は open・review・done。止めている記事 (保留) は、失敗の回数が上限に着いた open
// Thread-safety: thread-safe (org::Store の鍵で守る)
#pragma once
#include "knowledge/article.hpp"
#include "org/store.hpp"

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::knowledge {

//取得・分析の失敗をこの回数まで数えたら保留にする
inline constexpr std::int64_t kMaxAttempts = 4;

void ensure_schema(lapilli::sqlite::Database& db);
const std::vector<std::string>& integer_columns();

//---- 監視先と自動受付の設定 ----
std::vector<WatchTarget> watched_channels(org::Store& store);
bool is_watched(org::Store& store, const WatchTarget& target);
void change_watch(org::Store& store, const WatchTarget& target, bool add);
bool auto_receive(org::Store& store);	//既定は切
void set_auto_receive(org::Store& store, bool enabled);

//---- 受付 ----
struct Receipt {
	std::string team;
	std::string channel;	//Discord は discord:<サーバー>:<チャンネル>
	std::string event_id;
	Submission submission;
	bool once_per_message = false;	//同じ投稿の同じ記事は 1 回だけ (📚 と編集)
};
void receive_articles(org::Store& store, const Receipt& receipt);

//---- 仕事 ----
//仕事の行が無い記事に作る。知らせていない重複も知らせる
void seed_jobs(org::Store& store, const org::Clock& clock);
//記事の受付のスレッドへ返す文を積む (Discord は 1000 字、Slack は 3000 字ずつ)
void notify_article(org::Tx& tx, const org::Clock& clock, std::int64_t article_id, const std::string& body);
inline bool is_held(const std::string& state, std::int64_t attempts) { return state == "open" && attempts >= kMaxAttempts; }

//---- 採用の判断 ----
class DecisionRefused : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};
//action は adopt・skill・skip・retry。今の状態で行えなければ DecisionRefused
void decide(org::Store& store, const org::Clock& clock, std::int64_t article_id, const std::string& action, const std::string& actor);
struct Material {
	std::string name;
	std::string markdown;
};
//返信に添える採用資料
std::vector<Material> delivery_materials(org::Store& store, const std::string& notice);
//採用した文書。kind は knowledge・procedure・skill
std::optional<std::string> adopted_document(org::Store& store, std::int64_t article_id, const std::string& kind);
//送れずに止まった返信をもう一度送る。該当が無ければ false
bool retry_delivery(org::Store& store, std::int64_t seq);

//---- 段の結果 ----
std::optional<Json> stage_result(org::Tx& tx, std::int64_t article_id, std::int64_t generation, const std::string& stage);
void save_stage(org::Tx& tx, std::int64_t article_id, std::int64_t generation, const std::string& stage, const Json& result, std::int64_t now_ms);
void clear_stages(org::Tx& tx, std::int64_t article_id);

} // namespace concordia::knowledge
