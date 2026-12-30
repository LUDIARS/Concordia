// Domain: ana-engine
#include "ana/wire/registry.hpp"

#include <lapilli/test/check.hpp>

#include <set>
#include <string_view>

using namespace concordia::ana;
using namespace concordia::ana::wire;

namespace {

struct RowView {
	std::uint16_t number;
	std::string_view name;
};
//AIFormat c03a9d7 の protocol/README.md「番号の割り当て」。一度割り当てた番号は変わらない
constexpr RowView kOperationRows[] = {{0x0301, "Describe"}, {0x0302, "Execute"}, {0x0303, "GetStatus"}, {0x0304, "GetResult"}, {0x0305, "Cancel"}, {0x0306, "ReportEvent"}};
constexpr RowView kErrorRows[] = {{0x0001, "TRANSPORT_MALFORMED"}, {0x0002, "TRANSPORT_OPERATION_UNKNOWN"}, {0x0301, "VERSION_UNSUPPORTED"}, {0x0302, "UNAUTHENTICATED"},
	{0x0303, "INVALID_ARGUMENT"}, {0x0304, "FORBIDDEN"}, {0x0305, "APPROVAL_REQUIRED"}, {0x0306, "ORIGIN_REJECTED"}, {0x0307, "PIN_MISMATCH"}, {0x0308, "EXPIRED"},
	{0x0309, "IDEM_CONFLICT"}, {0x030a, "EVENT_CONFLICT"}, {0x030b, "NOT_FOUND"}, {0x030c, "GONE"}, {0x030d, "STALE_CANCEL"}, {0x030e, "CANCEL_UNSUPPORTED"},
	{0x030f, "PRECONDITION_FAILED"}, {0x0310, "NOT_READY"}, {0x0311, "BUSY"}, {0x0312, "UNAVAILABLE"}};

} // namespace

LAPILLI_TEST("every number is the one in the AIFormat ledger") {
	const auto registry = assigned_registry(65536);
	LAPILLI_CHECK_EQ(registry.operations.size(), std::size(kOperationRows));
	LAPILLI_CHECK_EQ(registry.errors.size(), std::size(kErrorRows));
	for (const auto& [number, name] : kOperationRows) {
		const auto operation = parse_operation(name);
		LAPILLI_CHECK(operation.has_value());
		LAPILLI_CHECK_EQ(registry.number_of(*operation).value_or(0), number);
		LAPILLI_CHECK(registry.operation_of(number) == operation);
	}
	for (const auto& [number, name] : kErrorRows) {
		const auto code = parse_error_code(name);
		LAPILLI_CHECK(code.has_value());
		LAPILLI_CHECK_EQ(registry.number_of(*code).value_or(0), number);
		LAPILLI_CHECK(registry.error_of(number) == code);
	}
}

LAPILLI_TEST("the link identity is the one in the transport document") {
	const auto registry = assigned_registry(65536);
	LAPILLI_CHECK_EQ(registry.alpn, std::string("ludiars-service/1"));
	LAPILLI_CHECK_EQ(registry.contract_version, 1);
	LAPILLI_CHECK_EQ(registry.max_frame_bytes, 65536u);
}

LAPILLI_TEST("no number is used twice and other numbers have no name") {
	const auto registry = assigned_registry(65536);
	std::set<std::uint16_t> operations;
	std::set<std::uint16_t> errors;
	for (const auto& [name, number] : registry.operations) LAPILLI_CHECK(operations.insert(number).second);
	for (const auto& [name, number] : registry.errors) LAPILLI_CHECK(errors.insert(number).second);
	//0x0101 は ux.documents.read と UX_UNAUTHENTICATED
	for (const std::uint16_t number : {0x0000, 0x0101, 0x0300, 0x0307, 0x7f01}) LAPILLI_CHECK(!registry.operation_of(number));
	for (const std::uint16_t number : {0x0000, 0x0101, 0x0300, 0x0313, 0x7f01}) LAPILLI_CHECK(!registry.error_of(number));
}

LAPILLI_TEST("a number is written in one form") {
	LAPILLI_CHECK_EQ(number_text(0x0301), std::string("0x0301"));
	LAPILLI_CHECK_EQ(number_text(0x030a), std::string("0x030a"));
}
