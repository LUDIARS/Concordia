// Hub の保管庫 (TS 版 adapters/{hub-db,sqlite-store,retention-repo}.ts、計画の決定 67)。Concordia 本体の DB とは別のファイルで、
// 本体 (トークンのコマンド・PR の知らせ・掃除) と Hub のプロセスが WAL で共有する。表の形は TS 版と同じ。
// 平文のトークンは持たない (SHA-256 だけ)。時刻は ISO 8601 (Date#toISOString と同じ形) で、文字の大小で比べる。
// Thread-safety: thread-safe
#pragma once
#include "org/store.hpp"
#include "unity_hub/contract.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace concordia::unity_hub {

struct Token {
	std::string id;
	std::string hash;
	std::string display_prefix;
	std::string user_id;
	std::string guild_id;
	std::optional<std::string> label;
	std::string created_at;
	std::string expires_at;
	std::optional<std::string> last_used_at;
	std::optional<std::string> revoked_at;
};

struct AuditEntry {
	std::string kind;	//auth・geo・operation・http・token
	std::optional<std::string> token_id;
	std::optional<std::string> user_id;
	std::optional<std::string> country;
	std::optional<std::string> ip;	//末尾を伏せた値だけを渡す
	std::string operation;
	std::string result;
	std::optional<std::string> detail{};
};

struct PullRequest {
	std::string repo;
	std::int64_t number = 0;
	std::string head_sha;
	std::string title;
	std::string url;
	bool draft = false;
};

struct SpecJob {
	std::int64_t id = 0;
	PullRequest pr;
};

struct SpecDraft {
	std::string id;
	std::string project;
	PullRequest pr;
	std::string praeforma_project_id;
	std::optional<std::string> fragment_id;
	std::optional<std::string> reconstruction_id;
	std::string status;	//draft・accepted・rejected
	std::string body;
	std::optional<std::string> reviewed_by;
	std::string created_at;
	std::string updated_at;
};

class HubStore {
public:
	//warn は監査を書けなかったときだけ (中身は渡さない)
	HubStore(lapilli::sqlite::Database db, std::function<std::int64_t()> now_ms, std::function<void(const std::string&)> warn);
	//ファイルを開く。create が false で無ければ nullptr
	static std::unique_ptr<HubStore> open(const std::filesystem::path& path, bool create, std::function<std::int64_t()> now_ms,
		std::function<void(const std::string&)> warn);

	void insert_token(const Token& token);
	std::optional<Token> find_token(const std::string& hash);
	std::vector<Token> tokens_of(const std::string& user_id);	//古い順
	void revoke_token(const std::string& id);
	void touch_token(const std::string& id);
	//since より後、until までに使えなくなったトークンの ID
	std::vector<std::string> revoked_between(std::int64_t since_ms);
	std::vector<std::string> expired_between(std::int64_t since_ms, std::int64_t until_ms);

	void record(const AuditEntry& entry);	//失敗しても投げない

	std::optional<Json> calliope_product(const std::string& project);

	bool enqueue_job(const PullRequest& pr);	//同じ PR の同じ head が既にあれば false
	std::optional<SpecJob> claim_job();	//未着手か、取り出してから 10 分過ぎた物を 1 件
	void finish_job(std::int64_t id, const std::optional<std::string>& error);
	void save_draft(const SpecDraft& draft);
	std::vector<SpecDraft> drafts_of(const std::string& project);	//新しい順に 200 件まで
	std::optional<SpecDraft> draft(const std::string& id);
	void set_draft_status(const std::string& id, const std::string& status);
	void review_draft(const std::string& id, const std::string& status, const std::string& reviewer, const std::optional<std::string>& comment,
		const std::string& reconstruction_id);

	//保存期間の掃除 (手順の名前・日数・1 回分)。src/retention が回す
	struct CleanupStep {
		const char* name;
		std::int64_t days;
		const char* sql;	//?1 は切る時刻、?2 は件数
	};
	static const std::vector<CleanupStep>& cleanup_steps();
	std::int64_t clean(const CleanupStep& step, std::int64_t cutoff_ms, std::int64_t limit);
	//その人の書き出し (ハッシュは出さない) と削除した件数。鍵は表の名前
	Json export_person(const std::string& user_id);
	Json erase_person(const std::string& user_id);

private:
	[[nodiscard]] std::string now() const;
	org::Store store_;
	std::function<std::int64_t()> now_ms_;
	std::function<void(const std::string&)> warn_;
};

} // namespace concordia::unity_hub
