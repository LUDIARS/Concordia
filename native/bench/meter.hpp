// Domain: control-cards
// 試作の測定の道具。形を 1 回ずつ順に回し、時間、場所の確保、DB の文の数を見る。1 つの .cpp からだけ読む (new を数えるため)。
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <new>
#include <string>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

namespace {
std::atomic<std::uint64_t> allocations{0}, queries{0};
}
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"	//数えるための new と delete は、malloc と free で対になっている
void* operator new(std::size_t size) {
	allocations.fetch_add(1, std::memory_order_relaxed);
	if (void* made = std::malloc(size ? size : 1)) return made;
	throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

extern "C" {
int __real_sqlite3_prepare_v2(sqlite3*, const char*, int, sqlite3_stmt**, const char**);
int __wrap_sqlite3_prepare_v2(sqlite3* db, const char* sql, int size, sqlite3_stmt** out, const char** tail) {
	queries.fetch_add(1, std::memory_order_relaxed);
	return __real_sqlite3_prepare_v2(db, sql, size, out, tail);
}
}

namespace concordia::bench {

using Clock = std::chrono::steady_clock;
inline volatile std::size_t sink = 0;
inline double micros(Clock::time_point from) { return std::chrono::duration<double, std::micro>(Clock::now() - from).count(); }

struct Form {
	std::string name;
	std::function<std::size_t()> body;
	std::vector<double> times{};
	std::uint64_t allocated = 0, queried = 0;
};

//形を順に回し、時間、確保、DB を引いた回数を見る。before は測らない
inline void measure(const std::string& title, std::vector<Form>& forms, int rounds, const std::function<void(std::size_t)>& before) {
	for (int round = 0; round < rounds + 2; ++round) {
		for (std::size_t i = 0; i < forms.size(); ++i) {
			auto& form = forms[(i + static_cast<std::size_t>(round)) % forms.size()];
			before(static_cast<std::size_t>(round));
			const auto allocated = allocations.load(), queried = queries.load();
			const auto from = Clock::now();
			sink = sink + form.body();
			const auto took = micros(from);
			form.allocated = allocations.load() - allocated;
			form.queried = queries.load() - queried;
			if (round >= 2) form.times.push_back(took);
		}
	}
	for (auto& form : forms) {
		std::ranges::sort(form.times);
		std::printf("| %s | %s | %.1f | %.1f | %llu | %llu |\n", title.c_str(), form.name.c_str(), form.times[form.times.size() / 2], form.times[(form.times.size() * 99) / 100],
			static_cast<unsigned long long>(form.allocated), static_cast<unsigned long long>(form.queried));
	}
	std::fflush(stdout);
}

} // namespace concordia::bench
