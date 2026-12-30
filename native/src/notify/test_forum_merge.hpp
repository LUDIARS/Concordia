// Domain: chat-platforms
// 審査の掲示のマージのボタン (計画の決定 46、P7j)。TS 版 src/discord/test-forum-merge-action.ts の写し。
//   - 受付は DB の条件付き更新 (claim_merge) で 1 件に絞り、押された投稿のボタンを外してから Revisor にマージを頼む。
//     同時に押す・操作面と知らせの両方のボタン・同期中の再押下でも、Revisor へのマージの要求は 1 回だけ
//   - 要求の直前に Revisor の実の状態を読む。読めない・対象が無い・open でなければマージは頼まない
//   - 結果 (完了・失敗・結果不明) はスレッドに普通の投稿で残す (メンションしない)。マージの成否は Revisor の応答と実の状態で決め、
//     その後の Discord の更新の失敗をマージの失敗にしない。応答を失ったときは受付を残し、結果不明として知らせる (二重のマージを防ぐ)
//   - 押せる人は P7e と同じ認可 (staff::authorize_staff_capability の merge_pr: 社員名簿の管理職以上と持ち主)。呼ぶ側が判定を渡す
// Revisor の原文は秘密を含みうるので、ログには分類と状態コードだけを書く。
#pragma once
#include "notify/test_surfaces.hpp"
#include "pr/revisor_work.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::notify {

//Revisor の local PR (TS 版 RevisorLocalPr のうち使う欄)
struct MergeTargetPr {
	std::string id;
	std::string repository;
	double number = 0;
	std::string status;
};

struct TestForumMergeRevisor {
	std::function<std::vector<MergeTargetPr>()> list;	//失敗は投げる
	std::function<void(const std::string& id)> merge;	//失敗は投げる (pr::RevisorMergeError で分類)
	std::function<std::optional<MergeTargetPr>(const std::string& id)> get;	//失敗は投げる (投げたら読めなかった扱い)
};

//押した人への答え (interaction の応答)。失敗は投げる
enum class MergeView { controls, clear, merge_button };
struct MergeInteraction {
	std::string user_id;
	std::string message_id;	//押されたボタンの投稿
	std::function<void(const std::string& content)> reply;	//本人にだけ見せる最初の答え
	std::function<void(MergeView view, const TestSurfaceRow& row)> update;	//押された投稿を書き換える最初の答え
	std::function<void(const std::string& content)> follow_up;	//本人にだけ見せる続きの答え
	std::function<void(MergeView view, const TestSurfaceRow& row)> edit_reply;	//押された投稿をもう一度書き換える
};

//スレッドへの知らせと操作面の書き直し (同期と共有)。失敗は投げる
struct TestForumSurfaceUi {
	std::function<void(const TestSurfaceRow&)> refresh_controls;
	std::function<void(const TestSurfaceRow&, const std::string& content)> post_notice;
};

struct TestForumMergeDeps {
	TestSurfaceRepository* surfaces = nullptr;
	TestForumMergeRevisor revisor;
	std::function<bool(const std::string& user_id)> is_merge_user_allowed;	//空なら誰も押せない
	std::optional<TestForumSurfaceUi> ui;
	std::function<void(const std::string&)> info;
	std::function<void(const std::string&)> warn;
};

//surface は押された時点の開いた行 (閉じていれば nullopt)
void merge_test(const MergeInteraction& interaction, const std::optional<TestSurfaceRow>& surface, const TestForumMergeDeps& deps);

//待つのをやめたマージが後で終わった (C++ 版だけ)。受付のまま残っている投稿へ書き、できなかったのなら受付を戻す。その投稿が無ければ false
bool settle_late_merge(const pr::RevisorSettled& settled, const TestForumMergeDeps& deps);

} // namespace concordia::notify
