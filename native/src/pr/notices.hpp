// Domain: governance
// Revisor の知らせの受け口と、受け口が使われるまでの読み直しの代わり (P7e、決定 41 の C4)。
//   - TS 版は Revisor の知らせを共有チャット (Discord) の投稿として受け、src/shared/revisor-terminal-notice.ts の書式で終局を読む。
//     C++ 版は Revisor 専用の受け口 (POST /v1/revisor/notices、Hub のサービスごとの鍵 x-hub-token) で同じ本文を受ける
//   - src/deploy/notice.ts の parseCheckoutPublishedNotice の写し (checkout の公開の知らせ。反映の追跡は P7g なので読むだけ)
//   - Revisor が受け口へ送るようになるまでの代わりとして、local PR の状態を読み直して終局の知らせと同じ本文を作る
//     (CONCORDIA_REVISOR_POLL_FALLBACK=1 のときだけ。初回は今の状態を覚えるだけで知らせない)
#pragma once
#include "pr/revisor.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::pr {

struct CheckoutPublishedNotice {
	std::optional<std::string> repository;
	std::optional<std::string> sha;
	std::optional<long long> pr_number;
};

std::optional<CheckoutPublishedNotice> parse_checkout_published_notice(const std::string& text);
lapilli::Json checkout_published_json(const std::optional<CheckoutPublishedNotice>& notice);

//終局の知らせの先頭行 (Revisor が共有チャットへ出す文と同じ)。kind は merged | bypass_merged | failed | action_required
std::string revisor_terminal_headline(const std::string& kind, const std::string& repository, long long number);

//local PR の状態から終局の種類を読む (merged → merged (要約には印が無いので、審査を通さないマージも merged)、審査の失敗 → failed、要対応 → action_required、それ以外は nullopt)
std::optional<std::string> terminal_kind_of(const LocalPr& pr);

struct NoticeWatcherDeps {
	std::function<std::vector<LocalPr>()> list_local_prs;
	//作った知らせ (出所 revisor・本文・時刻 ms)
	std::function<void(const std::string& text, std::int64_t ts)> notice;
	std::function<std::int64_t()> now;
};

//読み直しの代わり。前回から終局へ変わった PR だけを知らせる
//Thread-safety: thread-safe (前回の写しは mutex_ の中。NoticeWatcherDeps の関数は同時に呼ばれる)。再入: 鍵の中で now を呼ぶので、now から poll を呼ばない。notice は鍵を外してから呼ぶ
class RevisorNoticeWatcher {
public:
	explicit RevisorNoticeWatcher(NoticeWatcherDeps deps);
	//1 回読む (読めなければ throw。覚えた状態は変えない)。知らせた数を返す
	std::size_t poll();

private:
	NoticeWatcherDeps deps_;
	std::mutex mutex_;
	bool seeded_ = false;
	std::int64_t last_poll_ms_ = 0;	//前回の読み直しを始めた時刻
	std::map<std::string, std::string> last_;	//id → 終局の種類 (終局でなければ空)
};

} // namespace concordia::pr
