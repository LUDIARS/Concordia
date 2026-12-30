// Domain: ana-engine
// サービス間 transport で提供者へ話す口。TlsClient の上で共通 6 操作のうち 5 つを運ぶ。
//   - 応答が無い・切れた・配置か契約に合わない → unreachable (合わないときは接続も切る)
//   - 相手の error フレーム → refused。知らない番号は UNAVAILABLE として渡し、成功にも業務の失敗にもしない
//   - 送る前に止めたもの (番号・資格が無いなど) も unreachable。refused は相手が答えたときだけ
// Thread-safety: thread-safe。service_auth は呼び出しごとに、呼び出した糸で呼ぶ。
#pragma once
#include "ana/services/provider.hpp"
#include "ana/wire/registry.hpp"
#include "ana/wire/tls_client.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace concordia::ana::wire {

struct WireProviderOptions {
	Registry registry;
	//この提供者宛ての service の資格。要求ごとに取り直す。空なら送らない
	std::function<std::string(Operation operation)> service_auth;
	//通信の分の待ち。Execute では waitMs に足す
	std::chrono::milliseconds wait{10000};
	bool durable_ledger = false;
};

class WireProvider final : public ProviderClient {
public:
	WireProvider(WireProviderOptions options, std::shared_ptr<TlsClient> client);

	CallResult<DescribeReply> describe(const DescribeRequest& request, const CallAuth& auth) override;
	CallResult<ExecuteReply> execute(const ExecuteRequest& request, const CallAuth& auth) override;
	CallResult<Snapshot> get_status(const GetStatusRequest& request, const CallAuth& auth) override;
	CallResult<ExecuteReply> get_result(const GetResultRequest& request, const CallAuth& auth) override;
	CallResult<CancelReply> cancel(const CancelRequest& request, const CallAuth& auth) override;
	[[nodiscard]] bool durable_ledger() const override { return options_.durable_ledger; }

private:
	template <class T>
	CallResult<T> call(Operation operation, const Json& params, const Target* target, const CallAuth& auth, std::chrono::milliseconds wait,
		Checked<T> (*parse)(const Json&));
	//accept は data を契約として読み、合わなければ理由を返す
	CallResult<Json> exchange(Operation operation, const Json& params, const CallAuth& auth, std::chrono::milliseconds wait,
		const std::function<std::optional<ContractError>(const Json&)>& accept);

	WireProviderOptions options_;
	std::shared_ptr<TlsClient> client_;
};

} // namespace concordia::ana::wire
