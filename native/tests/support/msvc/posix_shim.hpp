// Domain: tooling
#pragma once

// MSVC でテストをビルドするときだけ全テストへ先に読み込む、POSIX の関数の置き換え。
// 移植したテストは mkdtemp / setenv / unsetenv / getpid を使うが、Windows の C ライブラリには無い。
// テストの本文を変えずに同じ検査を回すためのもので、製品のコードからは使わない。

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>

#include <process.h>

//ひな形の末尾の X を置き換えて、まだ無い名前のディレクトリを作る。作れなければ nullptr
inline char* mkdtemp(char* pattern) {
	static constexpr char kLetters[] = "abcdefghijklmnopqrstuvwxyz0123456789";
	const std::size_t length = std::strlen(pattern);
	std::size_t start = length;
	while (start > 0 && pattern[start - 1] == 'X') --start;
	if (length - start < 6) return nullptr;
	std::error_code error;
	//"/tmp" は Windows には初めから無い
	std::filesystem::create_directories(std::filesystem::path(pattern).parent_path(), error);
	std::random_device random;
	for (int attempt = 0; attempt < 100; ++attempt) {
		for (std::size_t i = start; i < length; ++i) pattern[i] = kLetters[random() % (sizeof kLetters - 1)];
		if (std::filesystem::create_directory(pattern, error)) return pattern;
	}
	return nullptr;
}

inline int setenv(const char* name, const char* value, int overwrite) {
	if (overwrite == 0 && std::getenv(name) != nullptr) return 0;
	return _putenv_s(name, value) == 0 ? 0 : -1;
}

inline int unsetenv(const char* name) { return _putenv_s(name, "") == 0 ? 0 : -1; }

inline int getpid_shim() { return _getpid(); }
#define getpid getpid_shim
