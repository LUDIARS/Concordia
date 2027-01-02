// Domain: control-cards
// 調和の宣言の誤りを、C++ を作る道具が断る事。断ると終了コードが 0 でなくなり、組み立てがそこで止まる (cmake/Harmony.cmake)。
#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>

#include <unistd.h>

using lapilli::Json;

namespace {

std::string read(const std::filesystem::path& path) {
	std::ifstream in(path, std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(in), {});
}
Json declared(const char* name) { return Json::parse(read(std::filesystem::path(HARMONY_DECLARATIONS) / name)); }

struct Made {
	int exit = 0;
	std::string said, code;
};
Made generate(const Json& declaration) {
	const auto folder = std::filesystem::temp_directory_path() / ("cc-harmony-" + std::to_string(::getpid()));
	std::filesystem::create_directories(folder);
	const auto in = folder / "one.harmony.json", out = folder / "one.hpp", said = folder / "said.txt";
	std::ofstream(in, std::ios::binary) << declaration.dump();
	const auto line = std::string(HARMONY_GEN) + " \"" + in.string() + "\" \"" + out.string() + "\" 2> \"" + said.string() + "\"";
	Made made;
	made.exit = std::system(line.c_str());
	made.said = read(said);
	if (made.exit == 0) made.code = read(out);
	std::filesystem::remove_all(folder);
	return made;
}
//1 か所だけ変えた宣言を断り、訳に words が入る事
void refused(const char* name, const std::function<void(Json&)>& change, const std::string& words) {
	auto one = declared(name);
	change(one);
	const auto made = generate(one);
	LAPILLI_CHECK(made.exit != 0);
	if (made.said.find(words) == std::string::npos) std::fprintf(stderr, "言った事: %s\n", made.said.c_str());
	LAPILLI_CHECK(made.said.find(words) != std::string::npos);
}
constexpr const char* kReminder = "card-reminder.harmony.json";
constexpr const char* kAnswer = "card-answer.harmony.json";

} // namespace

LAPILLI_TEST("置いてある宣言は、そのまま C++ になる") {
	LAPILLI_CHECK_EQ(generate(declared(kReminder)).exit, 0);
	LAPILLI_CHECK_EQ(generate(declared(kAnswer)).exit, 0);
}

LAPILLI_TEST("投機の対象に、送る・書く・読む端を書くと断る") {
	for (const auto* edge : {"send", "keep_reminder", "read"}) {
		refused(kAnswer, [edge](Json& one) {
			one["edges"] = {{"send", {{"outward", true}, {"in", {"Body"}}, {"out", "Body"}}}, {"keep_reminder", {{"writes", "card_list"}, {"in", {"Body"}}, {"out", "Body"}}},
				{"read", {{"reads", {"control_cards"}}, {"in", {"Body"}}, {"out", "Body"}}}};
			one["guess"]["steps"].push_back({{"do", edge}, {"in", {"body"}}, {"out", "body"}});
		}, "先に計算できない");
	}
}

LAPILLI_TEST("次に動く時刻の計算に、端を書くと断る") {
	refused(kReminder, [](Json& one) { one["ahead"]["wake"] = "clock"; }, "先に計算できない");
}

LAPILLI_TEST("1 つの値を 2 人が持つと断る") {
	refused(kReminder, [](Json& one) {
		one["monads"]["reminder"]["sees"] = Json::array();
		one["monads"]["reminder"]["owns"].push_back("control_cards");
	}, "値の書き手は 1 人だけ");
}

LAPILLI_TEST("他人が出した値を書こうとすると断る") {
	//カードの予定を、催促の MONAD の出した値で書く
	refused(kReminder, [](Json& one) {
		one["edges"]["keep_schedule"]["in"] = {"Reminder"};
		one["flow"]["steps"][3]["steps"][5]["then"][1]["together"][1]["in"] = {"reminder"};
	}, "持ち主の card が出した値だけ");
}

LAPILLI_TEST("持ち主のいない表を書く端、印の付かない表を見る先読みを断る") {
	refused(kReminder, [](Json& one) { one["monads"]["card"]["owns"] = Json::array(); }, "を持つ MONAD が無い");
	refused(kReminder, [](Json& one) { one["edges"]["version"]["reads"] = {"control_cards"}; }, "印 (version) が変わらない");
}

LAPILLI_TEST("まだ無い値、型の違う値、知らない項目を断る") {
	refused(kReminder, [](Json& one) { one["flow"]["steps"][3]["in"][0] = "nothing"; }, "まだ無い");
	refused(kReminder, [](Json& one) { one["flow"]["steps"][3]["in"][2] = "time"; }, "を渡す");
	refused(kReminder, [](Json& one) { one["hurry"] = true; }, "知らない項目 hurry");
}
