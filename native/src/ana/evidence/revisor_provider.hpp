// Domain: ana-engine
// Revisor の読取と remote の実測を、共通 IF の提供者 (service "revisor") として見せる内蔵の ProviderClient (共通 IF 案 §8.5.2)。
//   主題: review.evidence.read / publication.state.read / publication.main.verify。全部その場で終わる読取で、承認は要らない。
//   提出 (review.change.submit) は書込なので宣言しない (spec/feature/ana-cc.md の U16)。
//   - 結果の refs には表の出力だけを載せる。証跡そのものは on_evidence で、結果を確定する前に渡す
//   - Revisor が published と答えても、公開受領証か push した SHA が無ければ結論は unknown (理由 publication-receipt-missing)。
//     証跡の pushState は Revisor の答えのまま published で残る
//   - Thread-safety: thread-safe。RevisorProviderOptions の関数は、読んでいる糸から鍵を持たずに呼ぶ (同時に呼ばれ得る)
//   - 受付の台帳はメモリ。再起動で消えるので durable_ledger() は false (読取なので、出し直しても効果は無い)
#pragma once
#include "ana/evidence/git_remote.hpp"
#include "ana/evidence/revisor_source.hpp"
#include "ana/services/provider.hpp"

#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <string>

namespace concordia::ana {

//稼働中の宣言 (parse_catalog を通る)
Json revisor_catalog_json();

struct RevisorProviderOptions {
	//work に固定した公開の対象と remote の URL。登録が無ければ nullopt
	std::function<std::optional<RegisteredRemote>(const std::string& work_id)> target_of;
	RevisorSourceOptions source;
	GitRemoteOptions git;
	//証跡。PublicationBundle の JSON から、読めた所 (review / publication / remote) だけを持つもの (parse_publication_bundle で読める)
	std::function<void(const std::string& work_id, const Json& part)> on_evidence;
	//refs の evidence・proof の ID が指す記録 (読めなかった項目・観測の記録)。要らなければ空
	std::function<void(const std::string& record_id, const Json& record)> on_record;
	std::function<std::int64_t()> now;	//空なら今の時刻
};

class RevisorProvider final : public ProviderClient {
public:
	explicit RevisorProvider(RevisorProviderOptions options);

	CallResult<DescribeReply> describe(const DescribeRequest& request, const CallAuth& auth) override;
	CallResult<ExecuteReply> execute(const ExecuteRequest& request, const CallAuth& auth) override;
	CallResult<Snapshot> get_status(const GetStatusRequest& request, const CallAuth& auth) override;
	CallResult<ExecuteReply> get_result(const GetResultRequest& request, const CallAuth& auth) override;
	CallResult<CancelReply> cancel(const CancelRequest& request, const CallAuth& auth) override;
	[[nodiscard]] bool durable_ledger() const override { return false; }

	//依頼としてではなく、公開の状態を読んで on_evidence に渡す (取消の後に、出した変更の行方を見届けるため)
	void look(const std::string& work, const std::string& pr, const std::string& review);

private:
	//受け付けた 1 回の試行
	struct Entry {
		std::string tenant;
		std::string project;
		std::string idem;
		std::string input_hash;
		Target target;
		ExecuteReply reply;
	};
	struct Conclusion {
		std::string outcome;
		Json refs;
	};
	//主題の答え: 宣言した結論か、宣言した失敗
	using Answer = std::expected<Conclusion, RevisorFailure>;

	struct Admission {
		Entry* entry = nullptr;
		bool fresh = false;	//いま受け付けた (これから読む)。false なら前の受付の記録
	};

	std::expected<Entry*, CallFailure> find(const Context& ctx, const Target& target, const std::optional<std::string>& execution);
	std::expected<Admission, CallFailure> admit(const ExecuteRequest& request, const Action& action);
	Answer answer(const ExecuteRequest& request, std::int64_t limit_ms);
	Answer read_review_evidence(const RegisteredRemote& remote, const Json& args, std::int64_t limit_ms);
	Answer read_publication_state(const RegisteredRemote& remote, const Json& args, std::int64_t limit_ms);
	Answer verify_main(const RegisteredRemote& remote, const Json& args, std::int64_t limit_ms);
	//束のうち 1 つの節だけを入れて渡す
	template <class T>
	void emit(const RegisteredRemote& remote, const Json& args, std::optional<T> PublicationBundle::*section, const T& value) const;

	RevisorProviderOptions options_;
	Catalog catalog_;
	RevisorSource source_;
	GitRemote git_;
	std::mutex mutex_;
	std::list<Entry> entries_;	//受け付けた順
};

} // namespace concordia::ana
