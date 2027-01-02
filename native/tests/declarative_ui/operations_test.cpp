// Domain: declarative-ui
// 操作の一覧と、リポの monad/ の宣言が、Cc の操作の表と食い違わないこと。
#include "declarative_ui/assets.hpp"
#include "declarative_ui/operations.hpp"
#include "interfaces/catalog_parts.hpp"
#include "support/test_paths.hpp"

#include <lapilli/test/check.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace concordia;
using lapilli::Json;

namespace {

const std::filesystem::path kMonad = CONCORDIA_MONAD_DIR;

std::string file_text(const std::filesystem::path& path) {
	std::ifstream file(path, std::ios::binary);
	std::string text(std::istreambuf_iterator<char>(file), {});
	std::erase(text, '\r');
	return text;
}

//どの object にも 1 回ずつ
void visit(const Json& value, const std::function<void(const Json&)>& see) {
	if (value.is_object()) see(value);
	if (value.is_structured()) {
		for (const auto& each : value) visit(each, see);
	}
}

struct Declarations {
	Json app;
	std::map<std::string, Json> scenes, parts;
};
Declarations read_embedded() {
	Declarations out;
	const auto all = lapilli::json::try_parse(declarative_ui::assets::declarations());
	LAPILLI_CHECK(all.has_value());
	for (const auto& one : *all) {
		const auto kind = one.at("kind").get<std::string>();
		if (kind == "app") out.app = one;
		else (kind == "scene" ? out.scenes : out.parts)[one.at("name").get<std::string>()] = one;
	}
	return out;
}

} // namespace

LAPILLI_TEST("monad/interface の操作の一覧は、操作の表から作った物と同じ (CONCORDIA_UPDATE_UI=1 で書き直す)") {
	const auto path = kMonad / "interface" / "concordia.operations.json";
	const auto* update = std::getenv("CONCORDIA_UPDATE_UI");
	if (update != nullptr && std::string(update) == "1") std::ofstream(path, std::ios::binary) << declarative_ui::operations_text();
	LAPILLI_CHECK(file_text(path) == declarative_ui::operations_text());
}

LAPILLI_TEST("操作の一覧は、段と入力の形を持つ") {
	const auto operations = declarative_ui::operations_document().at("operations");
	LAPILLI_CHECK_EQ(operations.at("cards.list").at("level"), "read");
	LAPILLI_CHECK_EQ(operations.at("cards.triage").at("level"), "write");
	LAPILLI_CHECK_EQ(operations.at("cards.answer").at("level"), "human");
	LAPILLI_CHECK_EQ(operations.at("cards.answer").at("input").at("required"), Json::array({"id", "answer"}));
	LAPILLI_CHECK_EQ(operations.at("fronts.approve").at("level"), "human");
	LAPILLI_CHECK_EQ(operations.at("workflows.draft").at("level"), "write");
	//書式が書ける型は、1 つか、それと null の組
	for (const auto& [name, one] : operations.items()) {
		for (const auto& [field, schema] : one.at("input").at("properties").items()) {
			const auto type = schema.value("type", Json("object"));
			LAPILLI_CHECK(type.is_string() || (type.size() == 2 && type.back() == "null"));
		}
	}
}

LAPILLI_TEST("実行ファイルに入る宣言は、フォルダの宣言の全部") {
	std::set<std::string> files;
	for (const auto& entry : std::filesystem::directory_iterator(kMonad / "screens")) {
		const auto name = entry.path().filename().string();
		if (!name.ends_with(".json")) continue;
		const auto one = lapilli::json::try_parse(file_text(entry.path()));
		LAPILLI_CHECK(one.has_value());
		LAPILLI_CHECK_EQ(name, one->at("name").get<std::string>() + "." + one->at("kind").get<std::string>() + ".json");
		files.insert(name);
	}
	const auto all = read_embedded();
	LAPILLI_CHECK_EQ(files.size(), all.scenes.size() + all.parts.size() + 1);
}

LAPILLI_TEST("標準の画面が使う操作は、操作の表か、まだ口の無い物の一覧にあり、段も合う") {
	const auto all = read_embedded();
	const auto planned = lapilli::json::parse(declarative_ui::assets::planned_operations()).at("operations");
	//段。どちらにも無ければ空
	const auto level_of = [&](const std::string& op) -> std::string {
		if (const auto* operation = interfaces::find_operation(op)) return interfaces::level_name(operation->level);
		return planned.contains(op) ? planned.at(op).at("level").get<std::string>() : std::string();
	};
	for (const auto& [name, one] : planned.items()) LAPILLI_CHECK(interfaces::find_operation(name) == nullptr);	//口ができたら、答えの形を answers へ移す
	for (const auto& [name, part] : all.parts) {
		const auto reads = part.value("reads", Json::object());
		for (const auto& [key, read] : reads.items()) {
			const auto op = read.at("op").get<std::string>();
			LAPILLI_CHECK_EQ(level_of(op), "read");
			//画面だけが使う物を読むパーツは、個人の画面では開けない
			const auto* operation = interfaces::find_operation(op);
			if (operation != nullptr && !operation->web_only.empty()) LAPILLI_CHECK(part.value("own", false));
		}
		visit(part.at("body"), [&](const Json& one) {
			if (!one.contains("op")) return;
			const auto level = level_of(one.at("op").get<std::string>());
			LAPILLI_CHECK(level == "write" || level == "human");
		});
	}
}

LAPILLI_TEST("画面のために足した操作は、画面からだけ使える") {
	std::vector<interfaces::Operation> added;
	interfaces::add_screens_control(added);
	interfaces::add_screens_review(added);
	interfaces::add_screens_talk(added);
	interfaces::add_screens_org(added);
	interfaces::add_screens_settings(added);
	for (const auto& operation : added) {
		LAPILLI_CHECK(!operation.web_only.empty());
		LAPILLI_CHECK(!interfaces::offered_to_assistant(operation));
		//読む物でも、予算の記録のように人だけに見せる物がある。変える物を読む段に置かない
		LAPILLI_CHECK(operation.level != interfaces::Level::Read || operation.method == "GET");
	}
	//名前は重ならない
	std::set<std::string> names;
	for (const auto& operation : interfaces::catalog()) LAPILLI_CHECK(names.insert(operation.name()).second);
}

LAPILLI_TEST("標準のシーンには、必須パーツがそろっている") {
	const auto all = read_embedded();
	for (const auto& scene : all.app.at("scenes")) LAPILLI_CHECK(all.scenes.contains(scene.get<std::string>()));
	for (const auto& [name, scene] : all.scenes) {
		std::set<std::string> placed;
		const std::function<void(const Json&)> place = [&](const Json& one) {
			if (one.value("type", Json()) != "part") return;
			const auto part = one.at("part").get<std::string>();
			LAPILLI_CHECK(all.parts.contains(part));
			if (placed.insert(part).second) visit(all.parts.at(part).at("body"), place);
		};
		visit(scene.at("body"), place);
		const auto needs = scene.value("needs", Json::array());
		LAPILLI_CHECK(placed.empty() || !needs.empty());	//推奨ワークフローを書いていないシーンは置かない。パーツの無い入口 (hub-) は除く
		for (const auto& need : needs) LAPILLI_CHECK(placed.contains(need.at("part").get<std::string>()));
	}
}
