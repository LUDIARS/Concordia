// Domain: runtime-orchestration
// チームの議論の組み立てと寿命 (TS 版 src/discord/bot.ts の議論の配線と src/discord/{team-discussion-conversation,team-discussion-answer}.ts。
// 計画の決定 71、P9-11)。
//   - まとめ (CONCORDIA_TEAM_DISCUSSION) と自動の返事 (CONCORDIA_TEAM_DISCUSSION_REPLY) は別々に点ける。どちらかが点いていれば投稿を集める
//   - 繋がったら過去の投稿を読み直し、終わったチームから判定を始める。24 時間以内の質問は、まだ受け付けていなければ返事をする
// Thread-safety: observe は Gateway の糸、口は HTTP の糸から呼んでよい。start・stop は 1 本の糸から
#pragma once
#include "discussion/answerer.hpp"
#include "discussion/attachments.hpp"
#include "discussion/facilitator.hpp"
#include "discussion/notice.hpp"
#include "discussion/notion.hpp"
#include "discussion/posts.hpp"
#include "http/discussion_routes.hpp"
#include "http/slow_lane.hpp"
#include "shared/periodic.hpp"
#include "thinking/desk.hpp"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>

namespace concordia::app {

struct DiscussionRuntimeDeps {
	std::function<lapilli::sqlite::Database()> open_db;	//teams・team_surfaces は先にある
	std::shared_ptr<const teams::Guild> guild;	//本社のサーバー。無ければ口だけ
	bool facilitate = false;
	bool reply = false;
	std::optional<std::string> notion_token;	//無ければ Notion を使わない。委託なら環境が読むので使わない
	thinking::Desk* desk = nullptr;	//考える仕事を頼む口
	std::function<std::optional<std::string>(const std::string& key)> config;	//discord_config
	discussion::Fetch fetch;	//Notion と Discord の CDN
	std::function<void(const std::string&)> log;
};

class DiscussionRuntime {
public:
	//表を整える。DB の失敗は例外
	explicit DiscussionRuntime(DiscussionRuntimeDeps deps);
	~DiscussionRuntime() { stop(); }
	DiscussionRuntime(const DiscussionRuntime&) = delete;
	DiscussionRuntime& operator=(const DiscussionRuntime&) = delete;

	[[nodiscard]] http::DiscussionRouteDeps routes();
	[[nodiscard]] bool active() const { return deps_.guild && (deps_.facilitate || deps_.reply); }
	[[nodiscard]] std::string describe() const;

	void start();
	void stop();
	void observe(const std::string& event, const lapilli::json::Json& data);
	//Gateway が READY になった。初めてなら過去の投稿を読み直す
	void connected();

private:
	void on_message(const lapilli::json::Json& data, bool live);
	void receive(const discussion::Post& post, const std::string& team_id);
	void recover_history();
	void recover_team(const std::string& team_id);
	bool history_ready(const std::string& team_id);
	std::optional<discussion::RunResult> run(thinking::Work work);
	std::optional<std::vector<discussion::Material>> read_notion(const discussion::MaterialRequest& request);
	std::optional<std::vector<discussion::Material>> read_by_worker(const discussion::MaterialRequest& request);	//委託。環境のワーカーに読ませる
	std::vector<discussion::Material> without_notion(const discussion::MaterialRequest& request, const std::string& why);	//手元の資料だけで続ける。それも無ければ投げる
	[[nodiscard]] bool delegated() const { return deps_.desk && deps_.desk->delegated(); }
	bool pause(std::chrono::milliseconds time);	//止められたら false
	void send_loop();

	DiscussionRuntimeDeps deps_;
	std::atomic<bool> stopping_{false};
	std::atomic<bool> closed_{false};	//委託した仕事を受ける環境が無いと、もう記録した
	discussion::DiscussionStore store_;
	std::unique_ptr<discussion::PostCollector> collector_;
	discussion::AttachmentDeps attachments_;
	std::unique_ptr<discussion::NoticeDelivery> notices_;
	std::unique_ptr<discussion::NotionReader> notion_;
	std::unique_ptr<discussion::Facilitator> facilitator_;
	std::unique_ptr<discussion::Answerer> answerer_;
	std::mutex mutex_;
	std::condition_variable wake_;
	bool work_waiting_ = false;	//送る物が増えた
	bool history_started_ = false;
	std::optional<std::set<std::string>> recovering_;	//過去の投稿を読み終えていないチーム。繋がるまでは無し
	std::unique_ptr<http::SlowLane> intake_;	//投稿の記録 (受け取った順)
	std::unique_ptr<http::SlowLane> history_;
	std::unique_ptr<http::SlowLane> drafts_;	//判定と下書き
	std::unique_ptr<shared::Periodic> tick_;
	std::thread sender_;
};

} // namespace concordia::app
