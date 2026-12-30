// Domain: execution-worker
#include "worker/door.hpp"

#include <exception>
#include <thread>
#include <vector>

namespace concordia::worker {

namespace {

constexpr std::size_t kMaxLine = std::size_t{2} * 1024 * 1024;	//本文 256 KiB を JSON の文字列にした長さが入る
constexpr std::chrono::milliseconds kLineWithin{5000};

} // namespace

std::optional<std::string> read_line(Stream& stream, std::size_t max, std::chrono::milliseconds within) {
	const auto until = std::chrono::steady_clock::now() + within;
	std::string out;
	for (;;) {
		const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now());
		if (left.count() <= 0) return std::nullopt;
		auto part = stream.read_some(left);
		if (!part) return std::nullopt;
		const auto end = part->find('\n');
		out.append(*part, 0, end);
		if (out.size() > max) return std::nullopt;
		if (end != std::string::npos) return out;
	}
}

void serve(Listener& listener, int threads, const std::function<std::string(const std::string& line)>& answer) {
	std::vector<std::jthread> workers;
	workers.reserve(static_cast<std::size_t>(threads));
	for (int i = 0; i < threads; ++i) {
		workers.emplace_back([&listener, &answer] {
			try {
				while (const auto stream = listener.accept()) {
					if (const auto line = read_line(*stream, kMaxLine, kLineWithin)) (void)stream->write_all(answer(*line) + "\n", kLineWithin);
				}
			} catch (const std::exception&) {
				listener.stop();	//口を続けられない。全部の糸を終わらせて、呼んだ側が終わりを決める
			}
		});
	}
}

} // namespace concordia::worker
