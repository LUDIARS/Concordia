// Domain: tooling
// gh の身代わり。Windows では sh の台本を gh として起動できないので、テストは実行ファイルを置く。
// fail は 3 で終わり、sleep は長く待ち、ほかは受け取った引数をそのまま [ ] で囲んで出す。

#include <chrono>
#include <iostream>
#include <string_view>
#include <thread>

int main(int argc, char** argv) {
	if (argc > 1 && std::string_view(argv[1]) == "fail") {
		std::cerr << "oops\n";
		return 3;
	}
	if (argc > 1 && std::string_view(argv[1]) == "sleep") std::this_thread::sleep_for(std::chrono::seconds(5));
	for (int i = 1; i < argc; ++i) std::cout << '[' << argv[i] << ']';
	return 0;
}
