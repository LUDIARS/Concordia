#include "wire_config.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::ana;
using namespace concordia::ana::wire;
using concordia::ana::test::wire_config;

LAPILLI_TEST("the assignment is read as written") {
	const auto registry = parse_registry(wire_config());
	LAPILLI_CHECK(registry.has_value());
	LAPILLI_CHECK_EQ(registry->alpn, std::string("wire-test/1"));
	LAPILLI_CHECK_EQ(registry->port, 45999);
	LAPILLI_CHECK_EQ(registry->max_frame_bytes, 65536u);
	LAPILLI_CHECK_EQ(registry->contract_version, 1);
	LAPILLI_CHECK_EQ(registry->number_of(Operation::execute).value_or(0), 0x7f02);
	LAPILLI_CHECK(registry->operation_of(0x7f06) == Operation::report_event);
	LAPILLI_CHECK(registry->error_of(0x7f02) == ErrorCode::unauthenticated);
}

LAPILLI_TEST("the two transport errors are fixed") {
	auto config = wire_config();
	config["errors"] = Json::object();
	const auto registry = parse_registry(config);
	LAPILLI_CHECK(registry.has_value());
	LAPILLI_CHECK_EQ(registry->number_of(ErrorCode::transport_malformed).value_or(0), 0x0001);
	LAPILLI_CHECK_EQ(registry->number_of(ErrorCode::transport_operation_unknown).value_or(0), 0x0002);
	config["errors"] = {{"TRANSPORT_MALFORMED", "0x7f09"}};
	LAPILLI_CHECK(!parse_registry(config));
}

LAPILLI_TEST("what is not assigned stays unassigned") {
	auto config = wire_config();
	config["operations"].erase("Cancel");
	config["errors"].erase("BUSY");
	const auto registry = parse_registry(config);
	LAPILLI_CHECK(registry.has_value());
	LAPILLI_CHECK(!registry->number_of(Operation::cancel));
	LAPILLI_CHECK(!registry->operation_of(0x7f05));
	LAPILLI_CHECK(!registry->number_of(ErrorCode::busy));
}

LAPILLI_TEST("there is no default for any item") {
	LAPILLI_CHECK(!parse_registry(Json::object()));
	for (const char* key : {"alpn", "port", "maxFrameBytes", "contractVersion", "operations", "errors"}) {
		auto config = wire_config();
		config.erase(key);
		LAPILLI_CHECK(!parse_registry(config));
	}
}

LAPILLI_TEST("numbers of other contracts, duplicates and loose forms are refused") {
	const auto refused = [](const char* table, const char* name, const Json& number) {
		auto config = wire_config();
		config[table][name] = number;
		return !parse_registry(config).has_value();
	};
	//0x0101 は ux.documents.read と UX_UNAUTHENTICATED
	LAPILLI_CHECK(refused("operations", "Execute", "0x0101"));
	LAPILLI_CHECK(refused("errors", "FORBIDDEN", "0x0101"));
	for (const char* number : {"0x0000", "0x0001", "0x0002", "0x0010", "0x00ff", "0x0102", "0x0201"}) {
		LAPILLI_CHECK(refused("operations", "Execute", number));
		LAPILLI_CHECK(refused("errors", "FORBIDDEN", number));
	}
	LAPILLI_CHECK(refused("operations", "Execute", "0x7f01"));
	LAPILLI_CHECK(refused("errors", "FORBIDDEN", "0x7f01"));
	for (const Json& number : {Json(0x7f02), Json("7f02"), Json("0x7f2"), Json("0x7f020"), Json("0x-7f2"), Json("0x7g02"), Json("")}) LAPILLI_CHECK(refused("operations", "Execute", number));
	LAPILLI_CHECK(refused("operations", "Tell", "0x7f20"));
	LAPILLI_CHECK(refused("errors", "OOPS", "0x7f20"));
}

LAPILLI_TEST("limits and names have a range") {
	const auto refused = [](const char* key, const Json& value) {
		auto config = wire_config();
		config[key] = value;
		return !parse_registry(config).has_value();
	};
	LAPILLI_CHECK(refused("port", 0));
	LAPILLI_CHECK(refused("port", 65536));
	LAPILLI_CHECK(refused("maxFrameBytes", 5));
	LAPILLI_CHECK(refused("maxFrameBytes", 1 << 30));
	LAPILLI_CHECK(refused("contractVersion", 0));
	LAPILLI_CHECK(refused("alpn", ""));
	LAPILLI_CHECK(refused("alpn", "a b"));
	LAPILLI_CHECK(refused("alpn", std::string(256, 'a')));
	LAPILLI_CHECK(refused("extra", 1));
}
