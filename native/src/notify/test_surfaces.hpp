// Domain: chat-platforms
// 審査の掲示 (Test Forum) の投稿の記録 (TS 版 src/db/discord-test-surfaces-repo.ts の写しのうち同期と一括削除が使う分、P7i)。
// 表は TS 版と同じ discord_test_surfaces (移行 42・43・49・50・51)。無ければ TS 版の移行と同じ文で作り、あれば列を確かめる
// (足りなければ起動しない。既存の表は変えない)。scope は本社の "" (子会社の掲示は写さない)。
// マージの受付 (run_state の条件付きの書き換え・local_pr_id) は P7j で足した。テスト開始 (qa_run_id・session_id の書き込み) は写さない。
// Thread-safety: thread-safe (接続 1 本を mutex で守る。同期の糸とボタンの作業の列の糸から呼ばれる)
#pragma once
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::notify {

class TestSurfaceSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

//無ければ作る。あれば列を確かめ、足りなければ TestSurfaceSchemaError
void ensure_test_surface_schema(lapilli::sqlite::Database& db);

//TS 版 DiscordTestSurfaceRow (同期が読む列)
struct TestSurfaceRow {
	std::int64_t id = 0;
	std::string scope;
	std::string repo_origin;
	std::int64_t pr_number = 0;
	std::string head_sha;
	std::optional<std::string> repo_root_path;
	std::optional<std::string> head_branch;
	std::optional<std::string> worktree_path;
	std::string thread_id;
	std::string status;	//open | closed
	std::int64_t created_at = 0;
	std::optional<std::int64_t> closed_at;
	std::optional<std::string> close_reason;
	std::optional<std::string> content_hash;
	std::string run_state = "candidate";
	std::optional<std::string> controls_message_id;
	std::optional<std::string> check_status;
	std::optional<std::string> session_id;	//TS 版のテストセッション (C++ 版は読むだけ)
	std::optional<std::string> local_pr_id;
};

struct TestSurfaceCreate {
	std::string repo_origin;
	std::int64_t pr_number = 0;
	std::string head_sha;
	std::string repo_root_path;
	std::string head_branch;
	std::optional<std::string> worktree_path;
	std::string thread_id;
	std::optional<std::string> content_hash;
	std::optional<std::string> check_status;
};

struct RecordedPrKey {
	std::string repo_origin;
	std::int64_t pr_number = 0;
};

class TestSurfaceRepository {
public:
	//now_sec は created_at / closed_at (秒)。空なら今の時刻
	TestSurfaceRepository(lapilli::sqlite::Database db, std::string scope = "", std::function<std::int64_t()> now_sec = {});

	//掲示を作ったことのある PR (閉じた投稿も含む、生の値)
	std::vector<RecordedPrKey> list_recorded_pr_keys();
	//開いている投稿 (created_at, id の順)
	std::vector<TestSurfaceRow> list_open();
	//閉じた投稿 (一括削除の対象)
	std::vector<TestSurfaceRow> list_closed();
	std::optional<TestSurfaceRow> find_open(std::int64_t id);
	TestSurfaceRow create(const TestSurfaceCreate& input);
	void update_content(std::int64_t id, const std::string& head_sha, const std::optional<std::string>& content_hash,
		const std::optional<std::string>& check_status);
	void close(std::int64_t id, const std::string& reason);
	void set_controls_message_id(std::int64_t id, const std::string& message_id);
	void clear_controls_message_id(std::int64_t id);
	//---- マージの受付 (P7j) ----
	void set_local_pr_id(std::int64_t id, const std::string& local_pr_id);
	//Test OK で candidate / testing の開いた行だけを merging にする。取れたら true (二度押しでも 1 回だけ)
	bool claim_merge(std::int64_t id);
	//merging を戻す (テストセッションが有れば testing、無ければ candidate)
	void release_merge(std::int64_t id);
	void mark_merged(std::int64_t id);

private:
	std::vector<TestSurfaceRow> list(const char* status);
	lapilli::sqlite::Database db_;
	std::string scope_;
	std::function<std::int64_t()> now_sec_;
	std::mutex mutex_;
};

} // namespace concordia::notify
