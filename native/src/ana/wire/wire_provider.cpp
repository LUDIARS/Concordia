// Domain: ana-engine
#include "ana/wire/wire_provider.hpp"

#include "ana/contract/cbor.hpp"
#include "ana/wire/envelope.hpp"

#include <utility>

namespace concordia::ana::wire {

namespace {

std::unexpected<CallFailure> unreachable(std::string message) {
	return std::unexpected(CallFailure{CallFailure::Kind::unreachable, ErrorCode::unavailable, false, std::move(message), {}});
}

//相手の文を表示用に写す。渡した資格がそのまま返ってきていたら捨てる
std::string shown(const ErrorBody& error, const std::string& name, const RequestBody& request) {
	const auto leaks = [&error](const std::string& secret) { return !secret.empty() && error.message.contains(secret); };
	if (!is_text(error.message) || leaks(request.service_auth) || leaks(request.subject_auth)) return name;
	return name + ": " + error.message;
}

} // namespace

WireProvider::WireProvider(WireProviderOptions options, std::shared_ptr<TlsClient> client) : options_(std::move(options)), client_(std::move(client)) {}

CallResult<Json> WireProvider::exchange(Operation operation, const Json& params, const CallAuth& auth, std::chrono::milliseconds wait,
	const std::function<std::optional<ContractError>(const Json&)>& accept) {
	const std::string name(ana::name_of(operation));
	const auto number = options_.registry.number_of(operation);
	if (!number) return unreachable("送っていない: " + name + " の番号が割り当てられていない");
	auto encoded = cbor::encode(params);
	if (!encoded) return unreachable("送っていない: params を符号化できない (" + encoded.error().path + ")");
	RequestBody request{*number, options_.registry.contract_version, {}, auth.subject_proof.value_or(""), std::move(*encoded)};
	//空の証明を、人のいない要求として送らない
	if (auth.subject_proof && request.subject_auth.empty()) return unreachable("送っていない: 本人の証明が空");
	try {
		if (options_.service_auth) request.service_auth = options_.service_auth(operation);
	} catch (...) {
		//例外の文には資格が入りうるので出さない
		return unreachable("送っていない: service の資格を取れない");
	}
	if (request.service_auth.empty()) return unreachable("送っていない: service の資格が無い");
	auto body = encode_request(request);
	if (!body) return unreachable("送っていない: " + body.error().text());

	const auto answer = client_->call(std::move(*body), wait);
	if (!answer) return unreachable(answer.error());
	const auto violated = [&](const ContractError& error) {
		client_->drop(answer->generation);
		return unreachable("応答が契約に合わない: " + error.path);
	};
	const std::size_t limit = options_.registry.max_frame_bytes;
	if (answer->frame.kind == FrameKind::error) {
		const auto error = decode_error(answer->frame.body);
		if (!error) return violated(error.error());
		auto trace = decode_diagnostics(error->diagnostics, limit);
		if (!trace) return violated(trace.error());
		const auto code = options_.registry.error_of(error->code);
		const auto label = code ? std::string(ana::name_of(*code)) : "知らないエラー番号 " + number_text(error->code);
		return std::unexpected(CallFailure{CallFailure::Kind::refused, code.value_or(ErrorCode::unavailable), error->retryable,
			shown(*error, label, request), std::move(*trace)});
	}
	auto reply = decode_reply(answer->frame.body, limit);
	if (!reply) return violated(reply.error());
	if (const auto error = accept(reply->data)) return violated(*error);
	return std::move(*reply);
}

template <class T>
CallResult<T> WireProvider::call(Operation operation, const Json& params, const Target* target, const CallAuth& auth, std::chrono::milliseconds wait,
	Checked<T> (*parse)(const Json&)) {
	if (target != nullptr && target->pin.contract_version != options_.registry.contract_version) {
		return unreachable("送っていない: pin の contractVersion が通信の契約版と違う");
	}
	T value;
	auto reply = exchange(operation, params, auth, wait, [&value, parse](const Json& data) -> std::optional<ContractError> {
		auto parsed = parse(data);
		if (!parsed) return parsed.error();
		value = std::move(*parsed);
		return std::nullopt;
	});
	if (!reply) return std::unexpected(std::move(reply.error()));
	return Replied<T>{std::move(value), std::move(reply->chain_state), std::move(reply->trace)};
}

CallResult<DescribeReply> WireProvider::describe(const DescribeRequest& request, const CallAuth& auth) {
	return call(Operation::describe, to_json(request), nullptr, auth, options_.wait, parse_describe_reply);
}
CallResult<ExecuteReply> WireProvider::execute(const ExecuteRequest& request, const CallAuth& auth) {
	return call(Operation::execute, to_json(request), &request.target, auth, options_.wait + std::chrono::milliseconds(request.wait_ms), parse_execute_reply);
}
CallResult<Snapshot> WireProvider::get_status(const GetStatusRequest& request, const CallAuth& auth) {
	return call(Operation::get_status, to_json(request), &request.target, auth, options_.wait, parse_get_status_reply);
}
CallResult<ExecuteReply> WireProvider::get_result(const GetResultRequest& request, const CallAuth& auth) {
	return call(Operation::get_result, to_json(request), &request.target, auth, options_.wait, parse_get_result_reply);
}
CallResult<CancelReply> WireProvider::cancel(const CancelRequest& request, const CallAuth& auth) {
	return call(Operation::cancel, to_json(request), &request.target, auth, options_.wait, parse_cancel_reply);
}

} // namespace concordia::ana::wire
