// Domain: ana-engine
#include "ana/wire/registry.hpp"

#include <algorithm>
#include <format>

namespace concordia::ana::wire {

namespace {

template <class K>
std::optional<std::uint16_t> number_in(const std::map<K, std::uint16_t>& table, K key) {
	const auto found = table.find(key);
	if (found == table.end()) return std::nullopt;
	return found->second;
}
template <class K>
std::optional<K> name_in(const std::map<K, std::uint16_t>& table, std::uint16_t number) {
	const auto found = std::ranges::find(table, number, [](const auto& row) { return row.second; });
	if (found == table.end()) return std::nullopt;
	return found->first;
}

} // namespace

std::string number_text(std::uint16_t number) { return std::format("0x{:04x}", number); }

std::optional<std::uint16_t> Registry::number_of(Operation value) const { return number_in(operations, value); }
std::optional<std::uint16_t> Registry::number_of(ErrorCode value) const { return number_in(errors, value); }
std::optional<Operation> Registry::operation_of(std::uint16_t number) const { return name_in(operations, number); }
std::optional<ErrorCode> Registry::error_of(std::uint16_t number) const { return name_in(errors, number); }

Registry assigned_registry(std::uint32_t max_frame_bytes) {
	return Registry{
		.alpn = std::string(kAlpn),
		.max_frame_bytes = max_frame_bytes,
		.contract_version = kWireContractVersion,
		.operations = {{Operation::describe, 0x0301}, {Operation::execute, 0x0302}, {Operation::get_status, 0x0303}, {Operation::get_result, 0x0304},
			{Operation::cancel, 0x0305}, {Operation::report_event, 0x0306}},
		.errors = {{ErrorCode::transport_malformed, 0x0001}, {ErrorCode::transport_operation_unknown, 0x0002}, {ErrorCode::version_unsupported, 0x0301},
			{ErrorCode::unauthenticated, 0x0302}, {ErrorCode::invalid_argument, 0x0303}, {ErrorCode::forbidden, 0x0304}, {ErrorCode::approval_required, 0x0305},
			{ErrorCode::origin_rejected, 0x0306}, {ErrorCode::pin_mismatch, 0x0307}, {ErrorCode::expired, 0x0308}, {ErrorCode::idem_conflict, 0x0309},
			{ErrorCode::event_conflict, 0x030a}, {ErrorCode::not_found, 0x030b}, {ErrorCode::gone, 0x030c}, {ErrorCode::stale_cancel, 0x030d},
			{ErrorCode::cancel_unsupported, 0x030e}, {ErrorCode::precondition_failed, 0x030f}, {ErrorCode::not_ready, 0x0310}, {ErrorCode::busy, 0x0311},
			{ErrorCode::unavailable, 0x0312}},
	};
}

} // namespace concordia::ana::wire
