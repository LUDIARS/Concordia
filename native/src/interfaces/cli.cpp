// Domain: http-interface
#include "interfaces/cli.hpp"

#include "interfaces/run_check_command.hpp"
#include "interfaces/worker_token_command.hpp"

#include <algorithm>
#include <charconv>

namespace concordia::interfaces {

namespace {

constexpr int kRefused = 1;
constexpr int kUsage = 2;
constexpr int kNotConfirmed = 3;
constexpr int kUnknown = 4;

struct UsageError {
	std::string message;
};

std::string flag_of(const std::string& name) {
	auto out = "--" + name;
	std::replace(out.begin(), out.end(), '_', '-');
	return out;
}

std::string usage_of(const Operation& operation) {
	std::string out = "concordia-cli " + operation.group + " " + operation.verb;
	for (const auto& [where, field] : operation.inputs) {
		const auto& type = field.schema.at("type");
		std::string value = "<" + (type.is_string() ? type.get<std::string>() : std::string("json")) + ">";
		if (field.schema.contains("enum")) {
			value.clear();
			for (const auto& choice : field.schema.at("enum")) value += (value.empty() ? "" : "|") + choice.get<std::string>();
		}
		const auto part = flag_of(field.name) + " " + value;
		out += field.required ? " " + part : " [" + part + "]";
	}
	return out;
}

void print_group(std::ostream& out, const std::string& group) {
	for (const auto& operation : catalog()) {
		if (operation.group != group || !operation.web_only.empty()) continue;
		out << "  " << operation.verb << "  (" << level_name(operation.level) << ") " << operation.summary << "\n      " << usage_of(operation) << "\n";
		for (const auto& [where, field] : operation.inputs) {
			if (field.schema.contains("description")) out << "      " << flag_of(field.name) << ": " << field.schema.at("description").get<std::string>() << "\n";
		}
	}
}

void print_help(std::ostream& out, const std::string& group) {
	out << "concordia-cli <グループ> <動作> [--欄 値]…\n"
		   "concordia-cli help [グループ]・concordia-cli catalog [--markdown]\n"
		   "concordia-cli worker-token issue・rotate・revoke … ワーカーのトークンを頼む (許すのは画面)\n"
		   "concordia-cli run-check --ledger … --request … --route … 本物で動かした 1 件を段ごとに検収する (読むだけ)\n"
		   "段: read は読むだけ、write は Cc の記録を書く、human は人の権限が要る (管理トークンと、端末での確かめ)。\n"
		   "長い文は --欄-file <ファイル> で渡せる。鍵は CONCORDIA_CLIENT_TOKEN、場所は CONCORDIA_BASE_URL。\n\n";
	if (!group.empty()) return print_group(out, group);
	for (const auto& name : groups()) {
		std::string verbs;
		for (const auto& operation : catalog()) {
			if (operation.group == name && operation.web_only.empty()) verbs += " " + operation.verb;
		}
		out << "  " << name << ":" << verbs << "\n";
	}
}

Json value_of(const Field& field, const std::string& text) {
	const auto& type = field.schema.at("type");
	if (type == "integer") {
		std::int64_t number = 0;
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
		if (error != std::errc() || end != text.data() + text.size()) throw UsageError{flag_of(field.name) + " は整数です"};
		return number;
	}
	if (type == "boolean") {
		if (text != "true" && text != "false") throw UsageError{flag_of(field.name) + " は true か false です"};
		return text == "true";
	}
	if (type.is_array()) {
		auto parsed = lapilli::json::try_parse(text);
		if (!parsed) throw UsageError{flag_of(field.name) + " は JSON で書いてください"};
		return std::move(*parsed);
	}
	return text;
}

//"--欄 値" と "--欄-file 道" を読む。並びの欄はカンマで分けるか、何度も書く
Json read_input(const Operation& operation, const std::vector<std::string>& args, const CliDeps& deps) {
	Json out = Json::object();
	for (std::size_t i = 2; i < args.size(); i += 2) {
		const auto& flag = args[i];
		if (i + 1 >= args.size()) throw UsageError{flag + " の値がありません"};
		const Field* field = nullptr;
		bool from_file = false;
		for (const auto& input : operation.inputs) {
			if (flag == flag_of(input.field.name)) field = &input.field;
			else if (flag == flag_of(input.field.name) + "-file") {
				field = &input.field;
				from_file = true;
			}
		}
		if (field == nullptr) throw UsageError{"知らない欄です: " + flag + "\n" + usage_of(operation)};
		auto text = args[i + 1];
		if (from_file) {
			const auto read = deps.read_file ? deps.read_file(text) : std::nullopt;
			if (!read) throw UsageError{"読めません: " + text};
			text = *read;
		}
		if (field->schema.at("type") == "array") {
			auto& list = out[field->name];
			if (list.is_null()) list = Json::array();
			std::size_t start = 0;
			while (start <= text.size()) {
				const auto end = std::min(text.find(',', start), text.size());
				if (end > start) list.push_back(text.substr(start, end - start));
				start = end + 1;
			}
		} else if (out.contains(field->name)) {
			throw UsageError{flag + " が 2 度あります"};
		} else {
			out[field->name] = value_of(*field, text);
		}
	}
	std::string error;
	auto checked = checked_input(operation.fields(), &out, error);
	if (!checked) throw UsageError{error + "\n" + usage_of(operation)};
	return std::move(*checked);
}

//人の権限が要る操作。端末の前の人が中身を見て y と打ったときだけ、管理トークンを返す
std::optional<std::string> confirm(const Operation& operation, const Json& input, const CliDeps& deps) {
	if (!deps.terminal.interactive) {
		*deps.err << operation.name() << " は人の権限が要る操作です。人が端末で動かしてください (スクリプトや AI からは動きません)。\n";
		return std::nullopt;
	}
	*deps.err << operation.name() << ": " << operation.summary << "\n" << lapilli::json::stringify(input, 2) << "\n";
	if (operation.method != "GET" && deps.terminal.ask("行いますか? y と打つと行います: ") != "y") {
		*deps.err << "行いませんでした。\n";
		return std::nullopt;
	}
	auto token = deps.admin_token.value_or("");
	if (token.empty()) token = config::trim(deps.terminal.ask_secret("管理トークン: "));
	if (token.empty()) {
		*deps.err << "管理トークンがありません。\n";
		return std::nullopt;
	}
	return token;
}

} // namespace

int run_cli(const std::vector<std::string>& args, const CliDeps& deps) {
	if (args.empty() || args[0] == "help" || args[0] == "--help" || args[0] == "-h") {
		print_help(args.empty() ? *deps.err : *deps.out, args.size() > 1 ? args[1] : "");
		return args.empty() ? kUsage : 0;
	}
	if (args[0] == "catalog") {
		if (args.size() > 1 && args[1] == "--markdown") {
			*deps.out << catalog_markdown();
			return 0;
		}
		Json list = Json::array();
		for (const auto& operation : catalog()) {
			list.push_back(Json{{"name", operation.name()}, {"level", level_name(operation.level)}, {"summary", operation.summary}, {"input", input_schema(operation.fields())}});
		}
		*deps.out << lapilli::json::stringify(list, 2) << "\n";
		return 0;
	}
	if (args[0] == "run-check") return run_run_check({args.begin() + 1, args.end()}, deps);
	if (args[0] == "worker-token") return run_worker_token({args.begin() + 1, args.end()}, deps);
	const auto* operation = args.size() < 2 ? nullptr : find_operation(args[0] + "." + args[1]);
	if (operation == nullptr) {
		*deps.err << "知らない操作です: " << args[0] << (args.size() > 1 ? " " + args[1] : "") << "\nconcordia-cli help で一覧が出ます。\n";
		return kUsage;
	}
	if (!operation->web_only.empty()) {
		*deps.err << operation->name() << ": " << operation->web_only << "。\n";
		return kNotConfirmed;
	}
	try {
		const auto input = read_input(*operation, args, deps);
		std::optional<std::string> admin;
		if (operation->level == Level::Human && !(admin = confirm(*operation, input, deps))) return kNotConfirmed;
		const auto answer = send(deps.config, deps.fetch, call_of(*operation, input), admin);
		if (!answer.ok) {
			*deps.err << (answer.unknown ? std::string("結果が分かりません。作業は続いているかもしれません。送り直す前に、一覧で確かめてください")
						: answer.status == 0 ? std::string("Cc に届きません")
											 : "Cc が断りました (" + std::to_string(answer.status) + ")") << "\n";
		}
		*deps.out << lapilli::json::stringify(answer.body, 2) << "\n";
		return answer.ok ? 0 : answer.unknown ? kUnknown : kRefused;
	} catch (const UsageError& error) {
		*deps.err << error.message << "\n";
		return kUsage;
	}
}

} // namespace concordia::interfaces
