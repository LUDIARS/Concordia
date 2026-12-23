#include "unity_hub/token_command.hpp"

#include "org/store.hpp"

namespace concordia::unity_hub {

namespace {

//Discord の option の種類
constexpr int kSubcommand = 1;
constexpr int kString = 3;
constexpr const char* kWrongGuild = "このコマンドは GLab の Discord サーバーでだけ使えます。";

std::string day_of(const std::string& iso) { return iso.substr(0, 10); }

std::string issue_reply(const TokenDesk::Answer<IssuedToken>& answer) {
	if (!answer.value) {
		if (answer.refusal != TokenRefusal::limit_reached) return kWrongGuild;
		return "有効なトークンは 1 人 " + std::to_string(kActiveTokensPerUser) + " 本までです。 `/glab-unity-token list` で確認し、 不要なものを `revoke` してください。";
	}
	const auto& token = answer.value->token;
	return "🔑 GLab-UnityHub のトークンを発行しました (あなた専用)。\n```\n" + answer.value->plain +
		"\n```\n- **この表示は 1 回だけです。** Unity の `Foundation/GLab Hub` → セットアップに貼り付けてください。\n"
		"- 他人に渡さないでください。 漏れたら `/glab-unity-token revoke " + token.display_prefix + "` で失効できます。\n- 識別子: `" + token.display_prefix +
		"` / ラベル: " + token.label.value_or("なし") + " / 期限: " + day_of(token.expires_at);
}

std::string list_reply(const TokenDesk::Answer<std::vector<Token>>& answer) {
	if (!answer.value) return kWrongGuild;
	if (answer.value->empty()) return "有効なトークンはありません。 `/glab-unity-token issue` で発行できます。";
	std::string out = "あなたの有効なトークン:";
	for (const auto& token : *answer.value) {
		out += "\n- `" + token.display_prefix + "…` " + token.label.value_or("(ラベルなし)") + " / 発行 " + day_of(token.created_at) + " / 期限 " + day_of(token.expires_at) +
			" / 最終利用 " + (token.last_used_at ? day_of(*token.last_used_at) : "なし");
	}
	return out;
}

std::string revoke_reply(const TokenDesk::Answer<std::string>& answer) {
	if (answer.value) return "トークン `" + *answer.value + "…` を失効しました。 接続中の Unity は数秒以内に切断されます。";
	switch (answer.refusal) {
	case TokenRefusal::wrong_guild: return kWrongGuild;
	case TokenRefusal::prefix_too_short: return "識別子が短すぎます。 `/glab-unity-token list` に出る `glu_…` の識別子を指定してください。";
	case TokenRefusal::ambiguous: return "複数のトークンに当てはまります。 もう少し長く指定してください。";
	default: return "あなたの有効なトークンの中に、 その識別子のものはありません。";
	}
}

} // namespace

notify::SlashCommand token_command(std::shared_ptr<TokenDesk> desk) {
	notify::SlashCommand command;
	command.name = "glab-unity-token";
	command.description = "GLab-UnityHub (Unity 連携) のトークンを自分の分だけ発行・確認・失効する";
	const auto text = [](const char* name, const char* description, bool required) {
		return Json{{"type", kString}, {"name", name}, {"description", description}, {"required", required}, {"max_length", kTokenLabelMax}};
	};
	command.options = Json::array({
		Json{{"type", kSubcommand}, {"name", "issue"}, {"description", "自分用のトークンを発行する (表示は 1 回だけ)"},
			{"options", Json::array({text("label", "用途のメモ (例: 自宅PC)", false)})}},
		Json{{"type", kSubcommand}, {"name", "list"}, {"description", "自分の有効なトークンを確認する"}, {"options", Json::array()}},
		Json{{"type", kSubcommand}, {"name", "revoke"}, {"description", "自分のトークンを失効する"},
			{"options", Json::array({text("prefix", "list に出る識別子 (glu_…)", true)})}},
	});
	command.run = [desk = std::move(desk)](const notify::InteractionContext& context) {
		const TokenActor actor{context.user_id, context.guild_id};
		const auto sub = context.options.is_array() && !context.options.empty() ? context.options.front() : Json::object();
		std::optional<std::string> given;
		if (const auto options = sub.find("options"); options != sub.end() && options->is_array() && !options->empty()) given = org::text_of(options->front(), "value");
		const auto name = org::text_of(sub, "name").value_or("");
		if (name == "issue") return notify::InteractionReply{issue_reply(desk->issue(actor, given))};
		if (name == "list") return notify::InteractionReply{list_reply(desk->list(actor))};
		if (name == "revoke") return notify::InteractionReply{revoke_reply(desk->revoke(actor, given.value_or("")))};
		return notify::InteractionReply{"不明なサブコマンドです。"};
	};
	return command;
}

} // namespace concordia::unity_hub
