// Domain: http-interface
// concordia-cli の中身。引数を操作の一覧に照らし、Cc の口を呼んで答えを書く (spec/feature/cc-interfaces.md 第 4 章)。
// 終わり方: 0 成功、1 Cc が断った・届かない、2 使い方の誤り、3 人の確かめが無い、4 結果が分からない (送り直さず、一覧で確かめる)。
#pragma once
#include "interfaces/remote.hpp"

#include <functional>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

namespace concordia::interfaces {

struct CliTerminal {
	bool interactive = false;	//人が前にいる端末か (標準入力と標準エラーの両方)
	std::function<std::string(const std::string& prompt)> ask;
	std::function<std::string(const std::string& prompt)> ask_secret;	//打った字を出さない
};

struct CliDeps {
	RemoteConfig config;
	std::optional<std::string> admin_token;	//人の権限が要る操作だけが使う
	Fetch fetch;
	CliTerminal terminal;
	std::function<std::optional<std::string>(const std::string& path)> read_file;
	std::ostream* out = nullptr;
	std::ostream* err = nullptr;
};

int run_cli(const std::vector<std::string>& args, const CliDeps& deps);

} // namespace concordia::interfaces
