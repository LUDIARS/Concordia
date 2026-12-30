// Domain: configuration
// 設定のテスト (settings・bot_config) で使う道具: 期待値の読み込み・メモリの表・使い捨ての DB。
#pragma once
#include "config/env.hpp"
#include "settings/config_tables.hpp"
#include "shared/secret_box.hpp"
#include "support/test_paths.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/json.hpp>
#include <lapilli/sqlite.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <utility>

#ifdef _WIN32
#include "support/msvc/posix_shim.hpp"
#else
#include <stdlib.h>
#endif

namespace concordia::test {

using lapilli::json::Json;
using settings::SettingStore;

inline Json load_fixture(const std::string& name) {
	std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/" + name, std::ios::binary);
	std::stringstream text;
	text << in.rdbuf();
	return lapilli::json::parse(text.str());
}

//鍵の順を問わずに比べる
inline bool same(const Json& actual, const Json& expected, const std::string& what) {
	const auto a = nlohmann::json::parse(actual.dump());
	const auto e = nlohmann::json::parse(expected.dump());
	if (a == e) return true;
	std::cerr << "mismatch " << what << "\n  actual:   " << a.dump() << "\n  expected: " << e.dump() << "\n";
	return false;
}

struct MapReader final : settings::ConfigReader {
	std::map<std::pair<SettingStore, std::string>, std::string> rows;
	[[nodiscard]] std::optional<std::string> get(SettingStore store, const std::string& key) const override {
		const auto it = rows.find({store, key});
		if (it == rows.end()) return std::nullopt;
		return it->second;
	}
};

struct MapOps final : settings::ConfigOps {
	std::map<std::string, std::string> rows;
	[[nodiscard]] std::optional<std::string> get(SettingStore, const std::string& key) const override {
		const auto it = rows.find(key);
		if (it == rows.end()) return std::nullopt;
		return it->second;
	}
	void set(SettingStore, const std::string& key, const std::string& value) override { rows[key] = value; }
	void remove(SettingStore, const std::string& key) override { rows.erase(key); }
};

inline config::MapEnv env_of(const Json& values) {
	config::MapEnv env;
	for (const auto& [name, value] : values.items()) env.set(name, value.get<std::string>());
	return env;
}

struct TempDb {
	std::string dir;
	TempDb() {
		char pattern[] = "/tmp/concordia-p8-settings-XXXXXX";
		dir = mkdtemp(pattern);
	}
	~TempDb() { std::filesystem::remove_all(dir); }
	[[nodiscard]] lapilli::sqlite::Database open() const {
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		return lapilli::sqlite::Database::open(dir + "/cc.db", options);
	}
	[[nodiscard]] std::optional<std::string> raw(const std::string& table, const std::string& key) const {
		auto db = open();
		auto stmt = db.prepare("SELECT value FROM " + table + " WHERE key = ?");
		stmt.bind_all(key);
		return stmt.first([](const lapilli::sqlite::Statement& s) { return s.column_text(0); });
	}
};

//表の形 (parity/tools/ts-db.mjs の tableColumns と同じ)
inline Json table_shape(lapilli::sqlite::Database& db, const std::string& table) {
	Json out = Json::array();
	auto info = db.prepare("PRAGMA table_info(" + table + ")");
	info.for_each([&](const lapilli::sqlite::Statement& row) {
		out.push_back(Json{{"name", row.column_text(1)}, {"type", row.column_text(2)}, {"notnull", row.column_int64(3)},
			{"dflt_value", row.column_is_null(4) ? Json(nullptr) : Json(row.column_text(4))}, {"pk", row.column_int64(5)}});
	});
	return out;
}

inline shared::SecretBox box() { return shared::SecretBox(lapilli::crypto::sha256_raw("test-key")); }

} // namespace concordia::test
