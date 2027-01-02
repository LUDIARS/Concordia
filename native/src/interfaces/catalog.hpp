// Domain: http-interface
// 操作の一覧 (計画の決定 81、spec/feature/cc-interfaces.md)。CLI の命令・MCP の道具・クライアントの鍵の権限は、全部この表から作る。
// 1 行が 1 つの操作で、処理は /v1 の口が持つ。ここには名前・段・道・入力の型だけを書く。
// Thread-safety: 起動の後は変えない表と純関数だけ。
#pragma once
#include "interfaces/fields.hpp"

#include <lapilli/http/server.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::interfaces {

enum class Level {
	Read,	//何も変えない
	Write,	//Cc の中の記録を足す・直す。人の判断の代わりにはならない
	Human,	//人の権限が要る。MCP には出さず、クライアントの鍵では使えない
};
const char* level_name(Level level);
std::optional<Level> parse_level(std::string_view text);

enum class Where { Path, Query, Body };

struct Input {
	Where where;
	Field field;
};

struct Operation {
	std::string group;
	std::string verb;
	Level level = Level::Read;
	std::string method;
	std::string path;	//"/v1/control/cards/:id"
	std::string summary;
	std::vector<Input> inputs;
	Json fixed_body;	//いつも同じ値を送る欄 (null なら無し)
	std::string web_only;	//画面でしか使えない理由。空なら CLI でも使える

	[[nodiscard]] std::string name() const { return group + "." + verb; }
	[[nodiscard]] std::string tool_name() const;	//MCP の名前 (cards_list)
	[[nodiscard]] std::vector<Field> fields() const;
};

const std::vector<Operation>& catalog();
const Operation* find_operation(std::string_view name);
//グループの名前 (表の順)。画面からだけ使う物しか無いグループは入れない
std::vector<std::string> groups();

//Cc へ送る要求。input は検査を通った物
struct Call {
	std::string method;
	std::string path;	//問い合わせを含む
	std::optional<Json> body;
};
Call call_of(const Operation& operation, const Json& input);

//要求がどの操作か。道と方法が合い、問い合わせと本文に知らない欄が無いときだけ返す
const Operation* match_operation(const lapilli::http::ServerRequest& request);

//Web で話している Cc の AI に渡してよい操作か (read と write のうち、AI でも動き、人の承認を飛ばさない物)
bool offered_to_assistant(const Operation& operation);

//仕様書の第 7 章の表
std::string catalog_markdown();

} // namespace concordia::interfaces
