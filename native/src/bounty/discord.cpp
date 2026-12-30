// Domain: bug-bounty
#include "bounty/discord.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <map>

namespace concordia::bounty {

using lapilli::text::ascii_lower;
using lapilli::text::js_length;
using lapilli::text::js_slice;
using lapilli::text::js_trim;

namespace {

constexpr const char* kReportModal = "bounty:modal:report";
constexpr const char* kAmendPrefix = "bounty:modal:amend:";
constexpr const char* kChannelKey = "bounty_report_channel_id";
constexpr const char* kChannelName = "バグ報告";
constexpr const char* kChannelTopic = "バグバウンティの報告のうち、権限者の判断が要るもの (仕分けの失敗・再審・タスク作成の失敗など) を知らせます。報告は /bug から。";
constexpr const char* kBadId = "報告 id の形が正しくありません (br_ で始まる id)。";
constexpr const char* kBadModal = "この送信を受け付けられませんでした。";
constexpr std::size_t kMaxName = 32;
constexpr std::size_t kMaxProject = 64;
constexpr std::size_t kMaxChoices = 25;
constexpr std::size_t kMaxMessage = 2000;
constexpr int kSubCommand = 1;
constexpr int kString = 3;
constexpr int kDeferred = 5;
constexpr int kShort = 1;
constexpr int kParagraph = 2;

std::string error_text(const std::string& code) {
	static const std::map<std::string, std::string> kMessages = {
		{"unknown_project", "対象プロジェクトのコードが見つかりません。`/bug report` の project 候補から選ぶか、分からなければ空にしてください。"},
		{"project_outside_company_scope", "このサーバの関係プロジェクトではないため、対象にできません。"},
		{"public_name_invalid", "公開名は 32 文字までで、@ や < > ` 、リンク、改行を含められません。"},
		{"text_too_long", "本文が長すぎます。4000 文字までにしてください。"},
		{"report_not_found", "その報告 id は見つかりません。"},
		{"not_reporter", "取り下げられるのは報告した本人だけです。"},
		{"already_decided", "この報告は仕分けが済んでいるため、取り下げられません。"},
		{"state_changed", "報告の状態が変わったため、取り下げられませんでした。もう一度確認してください。"},
		{"not_awaiting_info", "この報告は情報不足の判定ではないため、追記できません。"},
		{"amendment_empty", "追記する内容を書いてください。"},
		{"not_appealable", "この報告は再審を求められる判定ではありません (対象外・重複・情報不足のときだけ)。"},
		{"appeal_used", "再審は 1 報告につき 1 回までです。"},
		{"reason_required", "理由を書いてください。"},
		{"not_authority", "閉じられるのは本社の管理職以上だけです。"},
		{"not_closable", "この報告は修正の段階にないため、閉じられません。"},
		{"evidence_required", "閉じる根拠 (反映を確認した事実) を書いてください。"},
	};
	const auto it = kMessages.find(code);
	return it == kMessages.end() ? "受け付けられませんでした (" + code + ")。時間をおいてもう一度お試しください。" : it->second;
}

PersonKey person(const std::string& user_id) { return {std::nullopt, "discord", user_id}; }
Actor actor(const std::string& user_id) { return {std::nullopt, person(user_id)}; }

//br_ と英数字 8〜64 文字
bool is_report_id(const std::string& id) {
	const auto rest = id.starts_with("br_") ? id.substr(3) : "";
	return rest.size() >= 8 && rest.size() <= 64 && std::all_of(rest.begin(), rest.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); });
}

struct Called {
	std::string sub;
	std::map<std::string, std::string> values;
	[[nodiscard]] std::string value(const std::string& name) const {
		const auto it = values.find(name);
		return it == values.end() ? "" : js_trim(it->second);
	}
};
Called read_call(const Json& options) {
	Called out;
	if (!options.is_array() || options.empty()) return out;
	const auto& sub = options.at(0);
	out.sub = org::text_of(sub, "name").value_or("");
	const auto values = sub.value("options", Json::array());
	for (const auto& option : values) out.values[org::text_of(option, "name").value_or("")] = org::text_of(option, "value").value_or("");
	return out;
}

Json field_row(const char* id, const char* label, int style, bool required, std::size_t max, const char* placeholder = nullptr, const std::string& value = "") {
	Json field{{"type", 4}, {"custom_id", id}, {"label", label}, {"style", style}, {"required", required}, {"max_length", max}};
	if (placeholder) field["placeholder"] = placeholder;
	const auto initial = js_slice(js_trim(value), 0, static_cast<long long>(max));
	if (!initial.empty()) field["value"] = initial;
	return Json{{"type", 1}, {"components", Json::array({std::move(field)})}};
}

Json sub_command(const char* name, const char* description, Json options) {
	return Json{{"type", kSubCommand}, {"name", name}, {"description", description}, {"options", std::move(options)}};
}
Json string_option(const char* name, const char* description, bool required, std::size_t max = 0) {
	Json out{{"type", kString}, {"name", name}, {"description", description}, {"required", required}};
	if (max > 0) out["max_length"] = max;
	return out;
}

Json command_options() {
	auto project = string_option("project", "対象プロジェクト (分からなければ省略)", false);
	project["autocomplete"] = true;
	const auto id = string_option("id", "報告 id", true);
	return Json::array({sub_command("report", "不具合を報告する (入力フォームを開く)", Json::array({project})),
		sub_command("name", "公開面に出す自分の名前を変える (省略すると匿名に戻す)", Json::array({string_option("name", "公開名 (32 文字まで)", false, kMaxName)})),
		sub_command("withdraw", "仕分け前の自分の報告を取り下げる", Json::array({id})),
		sub_command("amend", "情報不足と判定された自分の報告へ書き足す (入力フォームを開く)", Json::array({id})),
		sub_command("appeal", "自分の報告の判定に再審を求める (1 報告 1 回)", Json::array({id, string_option("reason", "再審を求める理由", true, kMaxReasonChars)})),
		sub_command("close", "[権限者] 反映を確認した報告を根拠付きで閉じる", Json::array({id, string_option("evidence", "閉じる根拠 (反映を確認した事実)", true, kMaxReasonChars)}))});
}

std::string run_sub(const DiscordDeps& deps, const Called& called, const std::string& user_id) {
	auto& bounty = *deps.bounty;
	if (called.sub == "name") {
		const auto name = bounty.intake.set_public_name(person(user_id), called.value("name"));
		return "公開名を「" + display_name("person", name) + "」にしました。";
	}
	const auto id = called.value("id");
	if (called.sub == "withdraw") return "報告 `" + bounty.intake.withdraw(id, actor(user_id)).id + "` を取り下げました。";
	if (!is_report_id(id)) return kBadId;
	if (called.sub == "appeal") {
		bounty.judgement.appeal(id, std::nullopt, person(user_id), called.value("reason"));
		return "報告 `" + id + "` の再審を申し出ました。権限者が決めたらこの受付口へ知らせます。";
	}
	if (called.sub != "close") throw BountyError("unknown_command");
	if (!deps.is_authority(user_id)) throw BountyError("not_authority");
	bounty.close.close(id, "discord:" + user_id, called.value("evidence"));
	return "報告 `" + id + "` を反映済みとして閉じました。";
}

Json project_choices(const DiscordDeps& deps, const std::string& typed) {
	const auto query = ascii_lower(js_trim(typed));
	Json out = Json::array();
	for (const auto& project : deps.projects()) {
		if (out.size() == kMaxChoices) break;
		if (!query.empty() && ascii_lower(project.code).find(query) == std::string::npos && ascii_lower(project.project).find(query) == std::string::npos) continue;
		out.push_back(Json{{"name", js_slice(project.code + " — " + project.project, 0, 100)}, {"value", project.code}});
	}
	return out;
}

//窓は閉じると入力が消えるので、断るときは書いた内容を本人にだけ返す
std::string refusal_with_draft(const std::string& reason, const Submission& input) {
	const auto what = js_trim(input.what_happened);
	const auto steps = js_trim(input.repro_steps);
	const auto project = input.project.value_or("");
	std::string draft = project.empty() ? "" : "対象プロジェクト: " + project + "\n\n";
	draft += "何が起きたか:\n" + what + (steps.empty() ? "" : "\n\n再現手順:\n" + steps);
	const auto head = reason + "\n\n入力した内容 (あなたにだけ表示しています):\n";
	const auto room = kMaxMessage - js_length(head) - 8;
	if (js_length(draft) > room) draft = js_slice(draft, 0, static_cast<long long>(room) - 1) + "…";
	for (std::size_t at = 0; (at = draft.find("```", at)) != std::string::npos; at += 3) draft.replace(at, 3, "'''");
	return head + "```\n" + draft + "\n```";
}

std::string submitted_text(const DiscordDeps& deps, const notify::ComponentInteraction& from, const Submission& input) {
	Receipt receipt;
	try {
		receipt = deps.bounty->intake.submit(input);
	} catch (const BountyError& error) {
		if (deps.log) deps.log("bounty report refused error=" + error.code);
		return refusal_with_draft(error_text(error.code), input);
	}
	const auto target = " (対象: " + receipt.project.value_or("未特定") + ")。";
	//再送 (受付済み) では告知を重ねない
	if (receipt.created && !deps.announce(from.channel_id, "バグ報告 `" + receipt.id + "` を受け付けました" + target) && deps.log) {
		deps.log("bounty announcement failed report=" + receipt.id);
	}
	return "報告 `" + receipt.id + "` を受け付けました" + target + "仕分け結果はこのチャンネルへ返します。\n公開名: " + receipt.reporter +
		"\n取り下げは `/bug withdraw`、公開名の変更は `/bug name` でできます。";
}

std::string answer_modal(const DiscordDeps& deps, const notify::ModalSubmit& submit) {
	const auto& from = submit.base;
	const auto field = [&](const char* name) {
		const auto it = submit.fields.find(name);
		return it == submit.fields.end() ? std::string() : js_trim(it->second);
	};
	if (from.custom_id == kReportModal) {
		Submission input;
		input.actor = actor(from.user_id);
		input.client_key = from.id;
		if (!field("project").empty()) input.project = field("project");
		input.what_happened = field("what_happened");
		input.repro_steps = field("repro_steps");
		input.public_name = field("public_name");	//空は今の設定のまま
		input.reply_to = Json{{"guild_id", *from.guild_id}, {"channel_id", from.channel_id}};
		return submitted_text(deps, from, input);
	}
	const auto id = from.custom_id.starts_with(kAmendPrefix) ? from.custom_id.substr(std::string_view(kAmendPrefix).size()) : "";
	if (!is_report_id(id)) return kBadModal;
	deps.bounty->intake.amend(id, actor(from.user_id), field("what_happened"), field("repro_steps"));
	return "報告 `" + id + "` へ追記しました。もう一度仕分けます。";
}

} // namespace

Json report_modal(const std::string& project, const std::string& public_name) {
	return Json{{"custom_id", kReportModal}, {"title", "バグ報告"}, {"components", Json::array({
		field_row("project", "対象プロジェクト (コード。分からなければ空)", kShort, false, kMaxProject, "例: Cc", project),
		field_row("what_happened", "何が起きたか", kParagraph, true, kMaxTextChars, "期待した動きと、実際に起きたこと"),
		field_row("repro_steps", "再現手順 (任意)", kParagraph, false, kMaxTextChars, "どうすると起きるか"),
		field_row("public_name", "公開名 (任意。空なら今の設定のまま)", kShort, false, kMaxName, "公開面に出してよい名前 (未設定は「匿名」)", public_name)})}};
}

Json amend_modal(const std::string& report_id) {
	return Json{{"custom_id", kAmendPrefix + report_id}, {"title", "バグ報告への追記"}, {"components", Json::array({
		field_row("what_happened", "何が起きたか (書き足す内容)", kParagraph, true, kMaxTextChars), field_row("repro_steps", "再現手順 (任意)", kParagraph, false, kMaxTextChars)})}};
}

notify::SlashCommand bug_command(DiscordDeps deps) {
	notify::SlashCommand command;
	command.name = "bug";
	command.description = "仕組みの不具合を報告する (バグバウンティ)";
	command.options = command_options();
	command.modal = [deps](const notify::InteractionContext& context) -> Json {
		const auto called = read_call(context.options);
		if (called.sub == "amend" && is_report_id(called.value("id"))) return amend_modal(called.value("id"));
		if (called.sub != "report") return nullptr;
		const auto reporter = deps.bounty->store.reporter_by_key(person(context.user_id));
		return report_modal(called.value("project"), reporter ? org::text_of(*reporter, "public_name").value_or("") : "");
	};
	command.choices = [deps](const notify::InteractionContext& context) { return project_choices(deps, notify::focused_value(context.options)); };
	command.run = [deps](const notify::InteractionContext& context) -> notify::InteractionReply {
		try {
			return {run_sub(deps, read_call(context.options), context.user_id)};
		} catch (const BountyError& error) {
			return {error_text(error.code)};
		}
	};
	return command;
}

bool handle_modal(const DiscordDeps& deps, const notify::ModalSubmit& submit) {
	const auto& from = submit.base;
	if (!from.custom_id.starts_with("bounty:")) return false;
	constexpr int kEphemeral = 64;
	const Json quiet{{"parse", Json::array()}};
	if (from.guild_id != deps.guild_id) {
		deps.responder.callback(from, Json{{"type", 4}, {"data", Json{{"content", std::string(notify::kInteractionOutsideGuild)}, {"flags", kEphemeral}, {"allowed_mentions", quiet}}}});
		return true;
	}
	//台帳へ書いてから答えるので、先に本人にだけ見える「考え中」を出す
	deps.responder.callback(from, Json{{"type", kDeferred}, {"data", Json{{"flags", kEphemeral}}}});
	std::string text;
	try {
		text = answer_modal(deps, submit);
	} catch (const BountyError& error) {
		text = error_text(error.code);
	} catch (const std::exception& error) {
		if (deps.log) deps.log(std::string("bounty modal failed: ") + error.what());
		text = notify::kInteractionFailed;
	}
	deps.responder.edit_original(from, Json{{"content", text}, {"allowed_mentions", quiet}});
	return true;
}

std::string ensure_report_channel(const teams::Guild& guild, const ChannelMemory& memory) {
	const auto channels = guild.channels();
	const auto saved = memory.get(kChannelKey);
	const teams::Channel* found = nullptr;
	for (const auto& channel : channels) {
		if (!channel.is(teams::ChannelType::text)) continue;
		if (saved == channel.id) {
			found = &channel;
			break;
		}
		if (!found && channel.name == kChannelName) found = &channel;
	}
	teams::NewChannel wanted;
	wanted.name = kChannelName;
	wanted.topic = kChannelTopic;
	const auto channel = found ? *found : guild.create_channel(wanted);
	//カテゴリの中にあれば外へ出す (バグ報告はトップレベルに置く)
	if (channel.parent_id) guild.move_channel(channel.id, std::nullopt, "bounty report channel moved out of category");
	memory.set(kChannelKey, channel.id);
	if (memory.get(kAuthorityChannelKey).value_or("").empty()) memory.set(kAuthorityChannelKey, channel.id);
	return channel.id;
}

} // namespace concordia::bounty
