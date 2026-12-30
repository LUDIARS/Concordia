// Domain: revisor-local-pr
// Revisor の長い仕事 (マージ・提出・審査) を、途中で Concordia が再起動しても続けられる形で頼む口。
// 実装は chain/revisor_operations (サービス間の通信)。渡されていなければ、RevisorWriter は今の HTTP の口を使う。
//   - 呼んだ糸で待つのは決めた時間まで。過ぎたら RevisorWorkContinues を投げて抜け、仕事は裏で追い続ける
//   - 裏で終わった物 (再起動の後に終わった物も) は、作るときに渡した関数へ RevisorSettled で知らせる
#pragma once
#include "pr/revisor_write.hpp"

#include <functional>
#include <optional>
#include <string>

namespace concordia::pr {

//待つのをやめた。仕事は続いていて、終わったら知らせる
class RevisorWorkContinues : public RevisorMergeError {
public:
	explicit RevisorWorkContinues(const std::string& message) : RevisorMergeError(message, std::nullopt, std::nullopt, true) {}
};

struct RevisorSettled {
	enum class What { merge, review };
	enum class End { done, failed, unknown };
	What what = What::merge;
	End end = End::unknown;
	std::string local_pr_id;	//受け付けの前に終わった提出では空
	std::string repository;	//分からなければ空
	double number = 0;	//分からなければ 0
	std::string check_status;	//審査の判定。分からなければ空
	bool merged = false;	//main に入った (審査の後の自動マージも)
	MergeFailure failure;	//マージができなかった理由
	bool waited = false;	//頼んだ人の全員が、待っていて結果を受け取った
};
using RevisorSettledHandler = std::function<void(const RevisorSettled&)>;

//Thread-safety: thread-safe
class RevisorWork {
public:
	virtual ~RevisorWork() = default;
	//main に入るまで待つ。断りと失敗は RevisorMergeError (code 付き)。同じ PR のマージが進んでいれば、それを一緒に待つ
	virtual void merge(const std::string& id, const std::string& head_sha) = 0;
	//受け付けて番号が決まるまで待つ。審査は待たない。失敗は RevisorRequestError
	virtual LocalPrSummary submit(const SubmitLocalPrInput& input) = 0;
	//審査のやり直しを受け付けるまで待つ。失敗は RevisorRequestError
	virtual void review(const std::string& id, const std::optional<std::string>& session_id) = 0;
};

//マージの結果の人への一行。頼んだ人が受け取った物と、審査の終わり (Revisor の知らせで出る) は空
std::string describe_settled(const RevisorSettled& settled);

} // namespace concordia::pr
