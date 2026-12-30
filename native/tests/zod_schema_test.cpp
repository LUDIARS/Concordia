// Domain: http-interface
// http/zod_schema: 組み立てた型の答えを、本物の zod v3 の答え (native/parity/tools/zod_schema.mjs) と全部の組で突き合わせる。
#include "http/zod_schema.hpp"
#include "support/test_paths.hpp"

#include <lapilli/test/check.hpp>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>

using namespace concordia::http;
using zod::Json;

namespace {

bool lowercase(std::string_view text) {
	return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return c >= 'a' && c <= 'z'; });
}

std::map<std::string, zod::Type> schemas() {
	return {
		{"string", zod::string().trim().min(2).max(5)},
		{"length", zod::string().length(3)},
		{"regex", zod::string().regex(lowercase).max(4)},
		{"regex_message", zod::string().regex(lowercase, "lowercase only")},
		{"url", zod::string().url().max(20)},
		{"integer", zod::number().integer().min(1).max(10)},
		{"positive", zod::number().positive()},
		{"nonnegative", zod::number().nonnegative().max(1.5)},
		{"boolean", zod::boolean()},
		{"literal", zod::literal("on")},
		{"enum", zod::enumeration({"a", "b"})},
		{"array", zod::array(zod::string().max(2), 1, 2)},
		{"record", zod::record(zod::number())},
		{"updates", zod::object({{"updates", zod::record(zod::unknown()).refine([](const Json& v) { return !v.empty(); }, "updates must not be empty")}})},
		{"object", zod::object({{"name", zod::string().min(1)}, {"age", zod::number().integer().optional()}, {"tag", zod::string().max(3).nullable().optional()},
					   {"on", zod::boolean().default_value(true)}})},
		{"strict", zod::object({{"name", zod::string().min(1)}, {"n", zod::number().optional()}}).strict()},
		{"passthrough", zod::object({{"name", zod::string()}}).passthrough()},
		{"nested", zod::object({{"entries", zod::array(zod::object({{"id", zod::string().max(3)}, {"kind", zod::enumeration({"x", "y"})}}).strict(), std::nullopt, 2)}}).strict()},
		{"refined", zod::object({{"a", zod::string().max(3)}, {"b", zod::string()}}).refine([](const Json& v) { return v.at("a") == v.at("b"); }, "a and b must match", {"b"})},
		{"union", zod::any_of({zod::string().max(2), zod::number().integer(), zod::object({{"k", zod::literal(1)}})})},
		{"discriminated", zod::discriminated_union("type", {{"s", zod::object({{"type", zod::literal("s")}, {"v", zod::string()}})},
															  {"n", zod::object({{"type", zod::literal("n")}, {"v", zod::number()}}).strict()}})},
	};
}

} // namespace

LAPILLI_TEST("組み立てた型は zod v3 と同じ値・同じ issues・同じ flatten を返す") {
	std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/zod_schema.json", std::ios::binary);
	std::stringstream text;
	text << in.rdbuf();
	const auto fixture = lapilli::json::parse(text.str());
	const auto types = schemas();
	LAPILLI_CHECK_EQ(fixture.at("cases").size(), types.size());
	for (const auto& entry : fixture.at("cases")) {
		const auto name = entry.at("name").get<std::string>();
		for (std::size_t i = 0; i < fixture.at("inputs").size(); ++i) {
			const auto& input = fixture.at("inputs")[i];
			const auto outcome = types.at(name).parse(input.contains("value") ? &input.at("value") : nullptr);
			const auto& expected = entry.at("results")[i];
			const auto what = name + " <- " + input.dump();
			if (expected.contains("value")) {
				if (!outcome.ok() || *outcome.value != expected.at("value")) std::cerr << what << ": " << outcome.message() << "\n";
				LAPILLI_CHECK(outcome.ok());
				LAPILLI_CHECK_EQ(outcome.value->dump(), expected.at("value").dump());
			} else {
				if (outcome.message() != expected.at("message").get<std::string>()) std::cerr << what << "\n";
				LAPILLI_CHECK_EQ(outcome.message(), expected.at("message").get<std::string>());
				LAPILLI_CHECK_EQ(outcome.flatten().dump(), expected.at("flatten").dump());
			}
		}
	}
}
