// Domain: observability
// 計算の仕事を Excubitor に頼む口: AWS の runner、別の拠点の Colab、別の OS での Revisor のビルド。
// 実装は chain/compute_operations (サービス間の通信)。開いていなければ渡されない。HTTP の口で頼む部分は C++ 版に無い。
//   1. submit_aws・submit_colab・dispatch_build で頼む。受け付けられるまで待ち、終わりは待たない
//   2. 頼んだ仕事が終わると、ComputeSettledHandler へ一度渡す。Concordia が途中で再起動しても、起動し直した後に渡す
//   3. AWS の仕事の終わりは「起動を確かめた所」。その後の進みと終わりは aws_job で読む
// 同じ番号 (job_id、idempotencyKey、requestId) の頼みは、Excubitor が同じ仕事として扱う。二度は動かない。
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace concordia::excubitor {

//できなかった理由。reason は Excubitor の語 (target-busy、launch_disabled など) か、下の kCompute… のどれか
class ComputeError : public std::runtime_error {
public:
	ComputeError(std::string reason, bool retryable, bool unknown = false)
		: std::runtime_error("Excubitor compute: " + reason), reason_(std::move(reason)), retryable_(retryable), unknown_(unknown) {}
	[[nodiscard]] const std::string& reason() const noexcept { return reason_; }
	//時間を置いて出し直せば通りうる
	[[nodiscard]] bool retryable() const noexcept { return retryable_; }
	//行われたかが分からない。偽なら、行われていない
	[[nodiscard]] bool unknown() const noexcept { return unknown_; }

private:
	std::string reason_;
	bool retryable_;
	bool unknown_;
};
//Concordia が付ける理由
inline constexpr const char* kComputeUnreachable = "excubitor-unreachable";
inline constexpr const char* kComputeUnanswered = "excubitor-unanswered";	//答えが来ないまま、待つのをやめた
inline constexpr const char* kComputeStopping = "concordia-stopping";
inline constexpr const char* kComputeInvalid = "invalid-argument";
inline constexpr const char* kComputeForbidden = "forbidden";
inline constexpr const char* kComputeUnauthenticated = "unauthenticated";
inline constexpr const char* kComputeBusy = "busy";
inline constexpr const char* kComputeTooMany = "too-many-followed";
inline constexpr const char* kComputeOtherWork = "same-key-other-content";	//進んでいる仕事と番号が同じで、中身が違う
inline constexpr const char* kComputeContentMismatch = "content-mismatch";	//受け取ったファイルが、知らされた大きさか SHA-256 と違う

enum class ComputeKind : std::uint8_t { aws_job, colab_job, revisor_build };

struct ComputeSettled {
	enum class End : std::uint8_t {
		succeeded,
		failed,
		cancelled,
		unknown,	//結果が分からない。aws_job か colab_job で確かめる。別の番号で頼み直さない
	};
	ComputeKind kind = ComputeKind::aws_job;
	std::string key;	//job_id、idempotencyKey、requestId
	std::string site;	//Colab だけ
	End end = End::unknown;
	std::string reason;	//成功でないとき。初めに失敗した段の理由
	lapilli::Json data = lapilli::Json(nullptr);	//AWS と Colab は Receipt、ビルドは {operationId, verdict}。無ければ null
};
using ComputeSettledHandler = std::function<void(const ComputeSettled&)>;

struct ComputeFile {
	std::string name;
	std::string sha256;
	std::string content;
};

//Thread-safety: thread-safe。どれも、できなければ ComputeError を投げる
class ComputeWork {
public:
	virtual ~ComputeWork() = default;

	// ---- 頼む。項目と値域は Excubitor の spec/interface/ の aws-compute.md、colab.md、operations.md が正 ----

	//job: {target_id, runner, job_id, inputs?, deadline}。返すのは {operationId, deadline}
	virtual lapilli::Json submit_aws(const lapilli::Json& job) = 0;
	//job: {idempotencyKey, ownerId, programId, ownerStart, sourceRevision, programSha256, gpu, deadlineAt, code, data}。返すのは {id, deadlineAt}
	virtual lapilli::Json submit_colab(const std::string& site, const lapilli::Json& job) = 0;
	//保存してある依頼を送らせ、結果を Revisor へ渡させる
	virtual void dispatch_build(const std::string& request_id) = 0;

	// ---- 読む・止める。返すのは今の Receipt ----

	//{targets, owner, credentials: {configured}}
	virtual lapilli::Json aws_targets() = 0;
	virtual lapilli::Json aws_job(const std::string& operation_id) = 0;
	//答えを失った頼みを、頼んだ側の番号で探す
	virtual lapilli::Json aws_job_of(const std::string& job_id) = 0;
	virtual lapilli::Json aws_cancel(const std::string& operation_id) = 0;
	virtual lapilli::Json colab_job(const std::string& site, const std::string& id) = 0;
	virtual lapilli::Json colab_cancel(const std::string& site, const std::string& id) = 0;
	//{files: [{name, bytes, sha256}]}
	virtual lapilli::Json colab_files(const std::string& site, const std::string& id) = 0;
	//大きさと SHA-256 を確かめてから返す
	virtual ComputeFile colab_file(const std::string& site, const std::string& id, const std::string& name) = 0;
};

} // namespace concordia::excubitor
