// Domain: chat-platforms
#include "notify/discord_commands.hpp"

#include "projects/views.hpp"
#include "shared/text.hpp"

#include <lapilli/text.hpp>

namespace concordia::notify {

using lapilli::json::Json;

SlashCommand budget_command() {
	SlashCommand command;
	command.name = "budget";
	command.description = "AI の相談の上限と使用の問い合わせ先を案内する (本人にだけ表示)";
	command.run = [](const InteractionContext&) { return InteractionReply{std::string(kSelfBudgetGuidance), true}; };
	return command;
}

namespace {

std::string label(const std::string& display) {
	if (display == "ok") return "正常";
	if (display == "degraded") return "一部に問題";
	if (display == "blocked") return "止まっている";
	if (display == "unreachable") return "届かない";
	if (display == "stale") return "観測が古い";
	return "不明";
}

std::string safe(const std::string& text, std::size_t max) {
	std::string out = shared::clip_text(text, max);
	for (auto& c : out) {
		if (c == '`' || c == '*' || c == '_' || c == '~' || c == '|' || c == '<' || c == '>' || c == '@' || c == '[' || c == ']') c = ' ';
	}
	return out;
}

} // namespace

std::string render_stat(const StatInputs& inputs) {
	std::string out = "## Concordia の状態\n動作: " + inputs.mode;
	const auto services = inputs.hub.contains("services") && inputs.hub["services"].is_array() ? inputs.hub["services"] : Json::array();
	std::size_t unreachable = 0;
	std::size_t stale = 0;
	std::size_t attention = 0;
	std::string lines;
	std::size_t omitted = 0;
	for (const auto& service : services) {
		const auto display = service.value("display", std::string("unknown"));
		if (display == "unreachable") ++unreachable;
		if (display == "stale") ++stale;
		const auto cards = service.contains("attention") && service["attention"].is_array() ? service["attention"].size() : 0u;
		attention += cards;
		std::string line = "\n- " + safe(service.value("name", service.value("code", std::string("?"))), 60) + ": " + label(display);
		if (cards) line += " (要注意 " + std::to_string(cards) + ")";
		//Discord の 2000 文字に収める (行の途中では切らない)
		if (omitted || lapilli::text::js_length(lines) + lapilli::text::js_length(line) > 1600) {
			++omitted;
			continue;
		}
		lines += line;
	}
	out += "\nHub: " + std::to_string(services.size()) + " サービス (届かない " + std::to_string(unreachable) + "・観測が古い " +
		std::to_string(stale) + "・要注意 " + std::to_string(attention) + ")";
	out += lines;
	if (omitted) out += "\n- ほか " + std::to_string(omitted) + " サービス";
	out += "\n開いている管制カード: " + (inputs.open_cards ? std::to_string(*inputs.open_cards) + " 件" : std::string("(DB なし)"));
	return out;
}

SlashCommand stat_command(std::function<StatInputs()> read) {
	SlashCommand command;
	command.name = "stat";
	command.description = "Concordia の状態 (Hub のサービスと開いている管制カード) を本人にだけ表示";
	command.run = [read = std::move(read)](const InteractionContext&) { return InteractionReply{render_stat(read()), true}; };
	return command;
}

namespace {

//TS 版 callConcordia が返す { error } の代わり。読み口 (/v1/project-codes) の error の符号と同じにする
struct ProjectRowsUnavailable : std::runtime_error {
	using std::runtime_error::runtime_error;
};

constexpr long long kMaxEmbedDescription = 4000;
constexpr long long kMaxMessageContent = 1900;
//ドメインレビューの ON を行頭 1 文字で示す。OFF は全角空白 (記号を並べると ON が目で拾えなくなる)
constexpr std::string_view kDomainReviewOn = "📑";
constexpr std::string_view kDomainReviewOff = "　";
constexpr std::string_view kNoProjectCodes = "project code はまだ登録されていません。";

std::optional<std::string> read_rows(const ProjectRowsReader& read, std::vector<projects::ProjectCodeRow>& rows) {
	try {
		rows = read();
		return std::nullopt;
	} catch (const ProjectRowsUnavailable& error) {
		return std::string(error.what());
	} catch (const std::exception&) {
		return std::string("project_codes_unreadable");
	}
}

std::string join_lines(const std::vector<std::string>& lines) {
	std::string out;
	for (std::size_t i = 0; i < lines.size(); ++i) out += (i == 0 ? "" : "\n") + lines[i];
	return out;
}

} // namespace

ProjectRowsReader project_rows_reader(const projects::ProjectCodesRepository* repo) {
	return [repo]() -> std::vector<projects::ProjectCodeRow> {
		if (repo == nullptr) throw ProjectRowsUnavailable("project_codes_unavailable");
		return repo->list();
	};
}

InteractionReply render_projects(const ProjectRowsReader& read) {
	std::vector<projects::ProjectCodeRow> rows;
	if (const auto error = read_rows(read, rows)) return InteractionReply{"project codes unavailable: " + *error, true, Json::array()};
	if (rows.empty()) return InteractionReply{std::string(kNoProjectCodes), true, Json::array()};
	std::vector<std::string> lines;
	for (const auto& row : rows) {
		lines.push_back(std::string(row.domain_review ? kDomainReviewOn : kDomainReviewOff) + " `" + row.code + "` " + row.project);
	}
	//ローカルのパスは出さない (一般の参照のコマンド。パスは登録の確かめにだけ出す)
	Json embed = Json::object();
	embed["title"] = "Concordia project code registry";
	embed["color"] = 0x5865f2;
	embed["description"] = projects::clip_project_code_list(join_lines(lines), kMaxEmbedDescription);
	Json footer = Json::object();
	footer["text"] = "正本: Concordia DB / " + std::string(kDomainReviewOn) + " = ドメインレビュー ON";
	embed["footer"] = std::move(footer);
	return InteractionReply{std::string(), true, Json::array({std::move(embed)})};
}

InteractionReply render_project_code_list(const ProjectRowsReader& read) {
	std::vector<projects::ProjectCodeRow> rows;
	if (const auto error = read_rows(read, rows)) {
		return InteractionReply{"⚠️ project code 一覧取得失敗: " + *error, true, Json::array()};
	}
	std::string content;
	if (rows.empty()) {
		content = std::string(kNoProjectCodes);
	} else {
		std::vector<std::string> lines;
		for (const auto& row : rows) lines.push_back("`" + row.code + "` " + row.project);
		content = join_lines(lines);
	}
	return InteractionReply{projects::clip_project_code_list(content, kMaxMessageContent), true, Json::array()};
}

SlashCommand projects_command(ProjectRowsReader read) {
	SlashCommand command;
	command.name = "projects";
	command.description = "Concordia の project code 登録一覧を表示";
	command.run = [read = std::move(read)](const InteractionContext&) { return render_projects(read); };
	return command;
}

namespace {

//TS 版 getString(name, true).trim()
std::string trimmed_option(const Json& options, std::string_view name) {
	if (!options.is_array()) return {};
	for (const auto& option : options) {
		if (!option.is_object() || !option.contains("name") || option.at("name") != Json(name)) continue;
		const auto value = option.find("value");
		if (value != option.end() && value->is_string()) return lapilli::text::js_trim(value->get<std::string>());
	}
	return {};
}

Json string_option(const char* name, const char* description) {
	return Json{{"type", 3}, {"name", name}, {"description", description}, {"required", true}};
}

//呼ばれたサブコマンドの名前とその引数
std::pair<std::string, Json> subcommand_of(const InteractionContext& context) {
	if (!context.options.is_array() || context.options.empty() || !context.options[0].is_object()) return {};
	const auto& first = context.options[0];
	const auto type = first.find("type");
	const auto name = first.find("name");
	if (type == first.end() || !type->is_number_integer() || type->get<std::int64_t>() != 1 || name == first.end() || !name->is_string()) return {};
	const auto options = first.find("options");
	return {name->get<std::string>(), options == first.end() ? Json::array() : *options};
}

} // namespace

InteractionReply project_code_add_reply(const ProjectCodeAddPorts& ports, const std::string& user_id, const Json& sub_options) {
	const auto call = ports.add(Json{{"code", trimmed_option(sub_options, "code")}, {"repo_path", trimmed_option(sub_options, "repo")}, {"added_by", "discord:" + user_id}});
	if (call.first < 200 || call.first > 299) return InteractionReply{"⚠️ project code 登録失敗: " + local_call_error(call), true, Json::array()};
	const auto& row = call.second.at("project_code");
	return InteractionReply{std::string(call.second.at("created").get<bool>() ? "✅ 登録しました" : "✅ 登録済みです") + ": `" + row.at("code").get<std::string>() + "` → " +
			row.at("project").get<std::string>() + "\n" + row.at("repo_path").get<std::string>(),
		true, Json::array()};
}

SlashCommand project_code_command(ProjectRowsReader read, std::optional<ProjectCodeAddPorts> add) {
	SlashCommand command;
	command.name = "project-code";
	command.description = "Concordia の project code registry を操作";
	command.options = Json::array({Json{{"type", 1}, {"name", "list"}, {"description", "現在の登録一覧を表示"}}});	//1 は SUB_COMMAND
	if (add) {
		command.options.push_back(Json{{"type", 1}, {"name", "add"}, {"description", "workspace 内の Git repository を project code として登録"},
			{"options", Json::array({string_option("code", "大文字小文字を区別する project code (例: MN)"), string_option("repo", "repository またはその配下の絶対パス")})}});
		//git を待つので先に考え中を返す (TS 版は add だけ。C++ 版は list も同じ道を通る)
		command.defer = true;
		command.guard = [allowed = add->allowed](const InteractionContext& context) -> std::optional<InteractionReply> {
			if (subcommand_of(context).first != "add" || (allowed && allowed(context.user_id))) return std::nullopt;
			return InteractionReply{std::string(kOwnerOnlyReply), true, Json::array()};
		};
	}
	command.run = [read = std::move(read), add = std::move(add)](const InteractionContext& context) {
		const auto [sub, options] = subcommand_of(context);
		if (sub == "list") return render_project_code_list(read);
		if (sub == "add" && add) return project_code_add_reply(*add, context.user_id, options);
		return InteractionReply{std::string(kInteractionUnknownCommand), true, Json::array()};
	};
	return command;
}

SlashCommand prs_command(pr::LocalGet get) {
	SlashCommand command;
	command.name = "prs";
	command.description = "GitHub PR のキューを表示する — Revisor local PR は /rv-prs (通常「PR」はそちら)";
	command.defer = true;
	command.run = [get = std::move(get)](const InteractionContext&) {
		return InteractionReply{pr::prs_command_reply(get), true, Json::array()};
	};
	return command;
}

SlashCommand rv_prs_command(pr::LocalGet get) {
	SlashCommand command;
	command.name = "rv-prs";
	command.description = "Revisor local PR の一覧 — LUDIARS で「PR」は原則こちら (GitHub PR は /prs)";
	Json repository = Json::object();
	repository["type"] = 3;	//STRING
	repository["name"] = "repository";
	repository["description"] = "owner/repo で絞り込む (例 LUDIARS/Concordia)";
	repository["required"] = false;
	command.options = Json::array({std::move(repository)});
	command.defer = true;
	command.run = [get = std::move(get)](const InteractionContext& context) {
		std::string value;
		if (context.options.is_array()) {
			for (const auto& option : context.options) {
				if (!option.is_object()) continue;
				const auto name = option.find("name");
				const auto given = option.find("value");
				if (name != option.end() && name->is_string() && name->get<std::string>() == "repository" && given != option.end() && given->is_string()) {
					value = given->get<std::string>();
				}
			}
		}
		return InteractionReply{pr::rv_prs_command_reply(get, value), true, Json::array()};
	};
	return command;
}

} // namespace concordia::notify
