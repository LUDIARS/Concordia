// Domain: tooling
// コーパスの全部のファイルを 1 度ずつ流す (libFuzzer の無いコンパイラでも CTest で回すため)。例外も落ちたのと同じに扱う。
#include "fuzz_target.hpp"

#include <lapilli/fs.hpp>

#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>

int main(int argc, char** argv) {
	if (argc != 2) {
		std::fputs("usage: fuzz_corpus_<target> <corpus dir>\n", stderr);
		return 2;
	}
	std::size_t count = 0;
	std::string name;
	try {
		for (const auto& entry : std::filesystem::directory_iterator(lapilli::fs::from_utf8(argv[1]))) {
			if (!entry.is_regular_file()) continue;
			name = lapilli::fs::to_utf8(entry.path().filename());
			std::ifstream in(entry.path(), std::ios::binary);
			const std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
			//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): libFuzzer の口はバイトを uint8_t* で受ける (§C2.5)
			LLVMFuzzerTestOneInput(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
			++count;
		}
	} catch (const std::exception& error) {
		std::fprintf(stderr, "%s: %s\n", name.c_str(), error.what());
		return 1;
	}
	std::printf("%zu inputs\n", count);
	//置き場を間違えたとき、0 件で通さない
	return count == 0 ? 1 : 0;
}
