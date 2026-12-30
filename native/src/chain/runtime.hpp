// Domain: service-chain
// サービス間の通信の組み立てと寿命。入口と資格 (ServiceLink)・控え (OperationLedger)・頼む操作 (ServiceOperations・RevisorOperations・ComputeOperations)・受ける操作 (DelegationService) を持つ。
// 一度だけ答える操作で呼ぶ相手 (Actio・Genius・Memoria) の口も、ここから渡す。
#pragma once
#include "chain/actio_link.hpp"
#include "chain/compute_operations.hpp"
#include "chain/delegation_service.hpp"
#include "chain/genius_link.hpp"
#include "chain/link_config.hpp"
#include "chain/memoria_link.hpp"
#include "chain/operation_ledger.hpp"
#include "chain/revisor_operations.hpp"
#include "chain/run_relay_service.hpp"
#include "chain/service_link.hpp"
#include "chain/service_operations.hpp"

#include <lapilli/sqlite.hpp>

#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace concordia::chain {

//Thread-safety: thread-safe
class Runtime {
	//start だけが作れる印
	struct Started {
		explicit Started() = default;
	};

public:
	explicit Runtime(Started) {}
	//頼んだ仕事が終わるたびに呼ぶ。呼び方は revisor_operations.hpp と compute_operations.hpp
	struct Settled {
		pr::RevisorSettledHandler revisor{};
		excubitor::ComputeSettledHandler compute{};
	};
	//始められなければ理由 (秘密の値は載せない)
	static std::expected<std::unique_ptr<Runtime>, std::string> start(const LinkConfig& config, lapilli::sqlite::Database db,
		std::function<void(const std::string&)> log, Settled settled);
	~Runtime();
	Runtime(const Runtime&) = delete;
	Runtime& operator=(const Runtime&) = delete;

	//Excubitor への仕事の口。Runtime より長く持たない
	excubitor::ServiceWork& excubitor() { return *operations_; }
	//Revisor への仕事の口。頼まない設定なら nullptr
	RevisorOperations* revisor() { return revisor_.get(); }
	//計算の仕事 (AWS、Colab、Revisor のビルド) の口。頼まない設定なら nullptr
	ComputeOperations* compute() { return compute_.get(); }
	//委託を受ける口。受けない設定なら nullptr。窓口 (Desk) は stop まで生かす
	DelegationService* delegations() { return delegations_.get(); }
	//ワーカー用 Cc の取り次ぎを受ける口。受けない設定なら nullptr。渡した台帳は stop まで生かす
	RunRelayService* run_relay() { return run_relay_.get(); }
	//その待ち受けの port。受けない設定なら 0
	[[nodiscard]] std::uint16_t worker_port() const { return link_->remote_port(); }
	//いま Cernere とのセッションが開いているか。切れたことは、長くて 15 秒ほど後に分かる
	[[nodiscard]] bool authority_open() const { return link_ && link_->authority_open(); }
	//公開の道のワーカーの身元を、Cernere の一覧で確かめる (worker_gate/authority.hpp)
	[[nodiscard]] ServiceLink& link() const { return *link_; }
	//Actio を呼ぶ口。頼まない設定なら空。Runtime より長く持ってよい (止めた後は、届かないと答える)
	[[nodiscard]] std::shared_ptr<actio::Link> actio() const { return actio_; }
	//Genius の検索の口。初めに使うときにつなぐ。Runtime より長く持ってよい
	[[nodiscard]] ana::CardSearch card_search() const { return card_search_; }
	//Memoria の HTTP の口 (base) への要求を、この通信で頼む関数。頼まない設定なら http をそのまま返す。Runtime より長く持ってよい
	[[nodiscard]] HttpFetch memoria(std::string base, HttpFetch http) const;
	[[nodiscard]] bool calls_memoria() const { return memoria_.has_value(); }
	//待っている操作を起こして (続きは次の起動で行う)、接続を閉じる。使っている糸を止める前に呼ぶ。重ねて呼んでよい
	void stop();

private:
	std::unique_ptr<DelegationService> delegations_;	//link_ が呼ぶので、link_ より長く生かす
	std::unique_ptr<RunRelayService> run_relay_;	//同じ
	std::shared_ptr<ServiceLink> link_;	//Actio・Genius・Memoria の口も持つ
	std::shared_ptr<ActioLink> actio_;
	ana::CardSearch card_search_;
	std::optional<SingleCaller> memoria_;
	std::unique_ptr<OperationLedger> ledger_;
	std::unique_ptr<ServiceOperations> operations_;
	std::unique_ptr<RevisorOperations> revisor_;
	std::unique_ptr<ComputeOperations> compute_;
};

} // namespace concordia::chain
