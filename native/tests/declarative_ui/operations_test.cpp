// Domain: declarative-ui
// 操作の一覧と、native/ui の宣言が、Cc の操作の表と食い違わないこと。
#include "declarative_ui/assets.hpp"
#include "declarative_ui/operations.hpp"
#include "interfaces/catalog.hpp"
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

using namespace concordia;
using lapilli::Json;

namespace {

const std::filesystem::path kUi = CONCORDIA_UI_DIR;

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

LAPILLI_TEST("native/ui の操作の一覧は、操作の表から作った物と同じ (CONCORDIA_UPDATE_UI=1 で書き直す)") {
	const auto path = kUi / "concordia.operations.json";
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
	//書式は、型を 1 つしか書けない
	for (const auto& [name, one] : operations.items()) {
		for (const auto& [field, schema] : one.at("input").at("properties").items()) LAPILLI_CHECK(!schema.contains("type") || schema.at("type").is_string());
	}
}

LAPILLI_TEST("実行ファイルに入る宣言は、フォルダの宣言の全部") {
	std::set<std::string> files;
	for (const auto& entry : std::filesystem::directory_iterator(kUi)) {
		const auto name = entry.path().filename().string();
		if (!name.ends_with(".json") || name.ends_with(".operations.json")) continue;
		const auto one = lapilli::json::try_parse(file_text(entry.path()));
		LAPILLI_CHECK(one.has_value());
		LAPILLI_CHECK_EQ(name, one->at("name").get<std::string>() + "." + one->at("kind").get<std::string>() + ".json");
		files.insert(name);
	}
	const auto all = read_embedded();
	LAPILLI_CHECK_EQ(files.size(), all.scenes.size() + all.parts.size() + 1);
}

LAPILLI_TEST("標準の画面が使う操作は、画面の口の一覧にあり、段も合う") {
	const auto all = read_embedded();
	for (const auto& [name, part] : all.parts) {
		const auto reads = part.value("reads", Json::object());
		for (const auto& [key, read] : reads.items()) {
			const auto* operation = interfaces::find_operation(read.at("op").get<std::string>());
			LAPILLI_CHECK(operation != nullptr && operation->level == interfaces::Level::Read);
		}
		visit(part.at("body"), [](const Json& one) {
			if (!one.contains("op")) return;
			const auto* operation = interfaces::find_operation(one.at("op").get<std::string>());
			LAPILLI_CHECK(operation != nullptr && operation->level != interfaces::Level::Read);
		});
	}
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
		LAPILLI_CHECK(scene.contains("needs") && !scene.at("needs").empty());	//推奨ワークフローを書いていないシーンは置かない
		for (const auto& need : scene.at("needs")) LAPILLI_CHECK(placed.contains(need.at("part").get<std::string>()));
	}
}
