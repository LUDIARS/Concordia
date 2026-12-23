// wire のテストで使う仮の割り当て。番号・ALPN・port はこのテストの中だけの値で、AIFormat の採番ではない。
#pragma once
#include "ana/wire/registry.hpp"

namespace concordia::ana::test {

inline Json wire_config() {
	return Json{{"alpn", "wire-test/1"}, {"port", 45999}, {"maxFrameBytes", 65536}, {"contractVersion", 1},
		{"operations", {{"Describe", "0x7f01"}, {"Execute", "0x7f02"}, {"GetStatus", "0x7f03"}, {"GetResult", "0x7f04"}, {"Cancel", "0x7f05"}, {"ReportEvent", "0x7f06"}}},
		{"errors", {{"VERSION_UNSUPPORTED", "0x7f01"}, {"UNAUTHENTICATED", "0x7f02"}, {"INVALID_ARGUMENT", "0x7f03"}, {"NOT_READY", "0x7f04"},
			{"BUSY", "0x7f05"}, {"UNAVAILABLE", "0x7f06"}, {"FORBIDDEN", "0x7f07"}}}};
}

} // namespace concordia::ana::test
