// Domain: ana-engine
// 契約例の fixture (W01) を読む。QA の受入用の入力は別のファイルに分ける。
#pragma once
#include "support/test_paths.hpp"

#include <lapilli/json.hpp>

#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace concordia::ana::test {

inline lapilli::Json fixture(const std::string& name) {
	std::ifstream file(std::string(CONCORDIA_ANA_FIXTURE_DIR) + "/" + name + ".json", std::ios::binary);
	if (!file) throw std::runtime_error("fixture not found: " + name);
	std::ostringstream text;
	text << file.rdbuf();
	return lapilli::json::parse(text.str());
}

} // namespace concordia::ana::test
