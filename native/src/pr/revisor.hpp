// Domain: revisor-local-pr
// Revisor の local PR の読み取り (TS 版 src/pr/revisor-client.ts の listLocalPrs・listOpenLocalPrs・baseUrl と toLocalPr、
// src/pr/revisor-http.ts の requestRevisorJson・失敗の分け方、src/pr/revisor-listing-overlay.ts、src/pr/revisor-endpoint.ts の
// isRevisorHealth と解決できないときの文、src/pr/revisor-read-cache.ts の写し)。
//   - ポートは Excubitor の "revisor" (観測値 → catalog の宣言。excubitor/service_port.hpp)。無ければ
//     `Excubitor service "revisor" has no valid port` (TS 版と同じ文、失敗の理由は無し)
//   - 一覧は審査中 (?state=open、10 秒) の詳しい行と、全件の要約 (?view=summary&state=all、30 秒) を同時に読み、
//     要約の並びに詳しい行を重ねる。要約が読めなければ open だけを返す (閉じた PR は「見えない」扱い)
//   - 読み取りには workflow token を送らない (Revisor は loopback からの GET に token を求めない)。x-concordia-actor: concordia を付ける
//   - 失敗は RevisorRequestError (timeout / unreachable / http_error / invalid_response、文は TS 版と同じ)。
//     届かないときの原因の文は Node の fetch と同じ "fetch failed" にする (接続先の詳細は載せない)
#pragma once
#include "excubitor/client.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::pr {

//TS 版 RevisorLocalPr
struct LocalPr {
	std::string id;
	double number = 0;
	std::string repository;
	std::string title;
	std::string author;
	std::string status = "unknown";	//分からなければ open にしない
	std::string check_status = "unknown";
	bool draft = false;
	std::string head_ref;
	std::string base_ref;
	std::string head_sha;
	std::optional<std::string> merge_commit_sha;
	std::optional<std::string> reviewed_head_sha;
	std::optional<std::string> reviewer;
	std::vector<std::string> labels;
	std::vector<std::string> reasons;
	std::vector<std::string> advisories;
	std::optional<std::string> human_question;
	std::string created_at;
	std::string updated_at;
	std::optional<std::string> session_id;
	std::string review_lane = "standard";	//fast | standard
};

//TS 版 toLocalPr (id・number・repository の型が違えば nullopt)
std::optional<LocalPr> to_local_pr(const lapilli::Json& item);
lapilli::Json local_pr_json(const LocalPr& pr);
lapilli::Json local_prs_json(const std::vector<LocalPr>& prs);
//TS 版 overlayOpenDetails (summaries が nullopt なら open をそのまま)
std::vector<LocalPr> overlay_open_details(const std::optional<std::vector<LocalPr>>& summaries, const std::vector<LocalPr>& open);

class RevisorRequestError : public std::runtime_error {
public:
	RevisorRequestError(const std::string& message, std::string reason, std::optional<int> status = std::nullopt)
		: std::runtime_error(message), reason_(std::move(reason)), status_(status) {}
	[[nodiscard]] const std::string& reason() const noexcept { return reason_; }
	[[nodiscard]] std::optional<int> status() const noexcept { return status_; }

private:
	std::string reason_;
	std::optional<int> status_;
};

//TS 版 revisorFailureReason (RevisorRequestError でなければ nullopt)
std::optional<std::string> revisor_failure_reason(const std::exception& error);

using RevisorFetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;

inline constexpr std::int64_t kRevisorTimeoutMs = 10000;
inline constexpr std::int64_t kRevisorSummaryTimeoutMs = 30000;
//Excubitor への照会の上限 (C++ 版の追加。口の答えの時間を限る)
inline constexpr std::int64_t kRevisorLookupTimeoutMs = 10000;

struct RevisorReaderOptions {
	//Excubitor の "revisor" (届かなければ throw、未登録は nullopt)
	std::function<std::optional<excubitor::Service>()> find;
	RevisorFetch fetch;	//空なら lapilli::http::fetch
	std::int64_t timeout_ms = kRevisorTimeoutMs;
	std::int64_t summary_timeout_ms = kRevisorSummaryTimeoutMs;
};

//Revisor の local PR の読み取り口 (TS 版 RevisorLocalPrReader)。テストは関数を差し替える
struct RevisorLocalPrReader {
	std::function<std::vector<LocalPr>()> list_local_prs;
	std::function<std::string()> base_url;
};

class RevisorReader {
public:
	explicit RevisorReader(RevisorReaderOptions options);
	//新しい順の local PR (審査中の詳しい行 + 要約)
	std::vector<LocalPr> list_local_prs() const;
	//審査中だけ (30 秒まで待つ)
	std::vector<LocalPr> list_open_local_prs() const;
	//http://127.0.0.1:<port>
	std::string base_url() const;
	RevisorLocalPrReader reader() const;

private:
	int resolve_port() const;
	RevisorReaderOptions options_;
};

//要求 1 回 (TS 版 requestRevisorJson + fetchListing の pullRequests の取り出し)。label は文の主語
std::vector<lapilli::Json> fetch_listing(const RevisorFetch& fetch, const std::string& url, std::int64_t timeout_ms, const std::string& label);

//TS 版 isRevisorHealth ({ ok: true, service: "revisor" })
bool is_revisor_health(const lapilli::Json& body);
//TS 版 RevisorEndpointResolver の失敗の文 (excubitor::EndpointResolver の文を Revisor の言い方に直す。P7e の書く口が使う)
std::string revisor_endpoint_unresolved_message(const std::string& lookup_state, std::size_t candidates);

//TS 版 SharedReadCache: 同じキーの取得を TTL の間は 1 回に畳む (取得中なら同じ結果を待つ)。失敗は覚えず、待っていた全員に投げる。
//invalidate は覚えた値と取得中の合流を捨てる (取得中の結果は載せ直さない)
//Thread-safety: thread-safe (覚えた値と取得中の印は mutex_ の中)。再入: load は鍵の外で呼ぶが、load から同じキーの get を呼ばない (自分の結果を待つ)。now は鍵の中で呼ぶ
template <class T>
class SharedReadCache {
public:
	SharedReadCache(std::int64_t ttl_ms, std::function<std::int64_t()> now) : ttl_ms_(ttl_ms), now_(std::move(now)) {}

	T get(const std::string& key, const std::function<T()>& load) {
		std::shared_future<T> running;
		std::shared_ptr<std::promise<T>> mine;
		std::uint64_t my_generation = 0;
		{
			std::lock_guard lock(mutex_);
			if (const auto found = fresh_.find(key); found != fresh_.end() && now_() - found->second.fetched_at < ttl_ms_) {
				return found->second.value;
			}
			if (const auto found = inflight_.find(key); found != inflight_.end()) {
				running = found->second.future;
			} else {
				mine = std::make_shared<std::promise<T>>();
				running = mine->get_future().share();
				my_generation = ++generation_;
				inflight_[key] = Flight{running, my_generation};
			}
		}
		if (!mine) return running.get();
		try {
			T value = load();
			{
				std::lock_guard lock(mutex_);
				const auto found = inflight_.find(key);
				if (found != inflight_.end() && found->second.generation == my_generation) {
					fresh_[key] = Entry{now_(), value};
					inflight_.erase(found);
				}
			}
			mine->set_value(value);
			return value;
		} catch (...) {
			{
				std::lock_guard lock(mutex_);
				const auto found = inflight_.find(key);
				if (found != inflight_.end() && found->second.generation == my_generation) inflight_.erase(found);
			}
			mine->set_exception(std::current_exception());
			throw;
		}
	}

	void invalidate(const std::optional<std::string>& key = std::nullopt) {
		std::lock_guard lock(mutex_);
		if (!key) {
			fresh_.clear();
			inflight_.clear();
			return;
		}
		fresh_.erase(*key);
		inflight_.erase(*key);
	}

private:
	struct Entry {
		std::int64_t fetched_at = 0;
		T value;
	};
	struct Flight {
		std::shared_future<T> future;
		std::uint64_t generation = 0;
	};
	std::int64_t ttl_ms_;
	std::function<std::int64_t()> now_;
	std::mutex mutex_;
	std::map<std::string, Entry> fresh_;
	std::map<std::string, Flight> inflight_;
	std::uint64_t generation_ = 0;
};

} // namespace concordia::pr
