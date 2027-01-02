// Domain: http-interface
// 操作の一覧のうち、Cc の画面だけが使う物 (設定と決まり)。処理と許可は /v1 の口が持つ。
// 秘密の値 (トークン・署名の鍵) を入れる口は、ここに足さない。画面に出すのは、あるかどうかと、作る・消すだけ。
#include "interfaces/catalog_parts.hpp"

namespace concordia::interfaces {

namespace {

constexpr std::size_t kNameMax = 64;
constexpr std::size_t kTextMax = 2000;

//Bot の起動・停止・再接続と、つなぎ先の設定
void add_bot(std::vector<Operation>& out, const char* group, const std::string& root, const std::string& name, std::vector<Input> fields) {
	out.push_back(screen(read(group, "status", (root + "/config").c_str(), (name + " とのつなぎの設定と、Bot の様子。秘密は、あるかどうかだけ").c_str())));
	out.push_back(screen(human(group, "save", "PUT", (root + "/config").c_str(), (name + " とのつなぎの設定を変える。秘密は変えない").c_str(), std::move(fields))));
	for (const auto& [verb, summary] : {std::pair{"start", " の Bot を動かす"}, std::pair{"stop", " の Bot を止める"}, std::pair{"restart", " の Bot をつなぎ直す"}}) {
		out.push_back(screen(human(group, verb, "POST", (root + "/" + verb).c_str(), (name + summary).c_str())));
	}
}

void add_integrations(std::vector<Operation>& out) {
	add_bot(out, "slack-bot", "/v1/admin/slack", "Slack", {body_optional(flag("enabled")), body_optional(nullable(text("channel_id", 0, kNameMax)))});
	out.push_back(screen(read("slack-bot", "members", "/v1/admin/slack/member-map", "Discord の ID から Slack の ID を引く対応表")));
	add_bot(out, "discord-bot", "/v1/admin/discord", "Discord",
		{body_optional(flag("enabled")), body_optional(nullable(text("guild_id", 0, kNameMax))), body_optional(nullable(text("application_id", 0, kNameMax))), body_optional(flag("permission_requests_enabled")),
			body_optional(flag("message_optimization_enabled"))});
	out.push_back(screen(read("revisor-link", "status", "/v1/admin/revisor/config", "Revisor に渡すトークンがあるか")));
	out.push_back(screen(human("revisor-link", "clear", "PUT", "/v1/admin/revisor/config", "Revisor に渡すトークンを消す", {}, Json{{"workflow_token", nullptr}})));
}

void add_nexus_settings(std::vector<Operation>& out) {
	out.push_back(screen(read("nexus-settings", "list", "/v1/nexus/settings", "各自の Nexus の設定のうち、持ち主が認めるまで効かない変更と、認めた分")));
	for (const auto& [verb, summary] : {std::pair{"approve", "待っている変更を認める"}, std::pair{"decline", "待っている変更を断る"}}) {
		out.push_back(screen(human("nexus-settings", verb, "POST", (std::string("/v1/nexus/settings/:site/") + verb).c_str(), summary, {in_path("site"), body(text("requestId", 1, 200))})));
	}
	out.push_back(screen(human("nexus-settings", "revoke", "POST", "/v1/nexus/settings/:site/revoke", "認めた分を全部取り消す", {in_path("site")})));
}

void add_reactions(std::vector<Operation>& out) {
	out.push_back(screen(read("reactions", "status", "/v1/admin/reaction-workflow", "リアクションで作業を始める機能が入か。始められる人の数")));
	out.push_back(screen(human("reactions", "switch", "PUT", "/v1/admin/reaction-workflow", "リアクションで作業を始める機能を入れる・切る", {body(flag("enabled"))})));
	out.push_back(screen(read("reactions", "mappings", "/v1/admin/reaction-mappings", "絵文字と動きの対応。初めからの分と、足した分")));
	out.push_back(screen(human("reactions", "map", "PUT", "/v1/admin/reaction-mappings", "絵文字に動きを割り当てる", {body(text("emoji", 1, 32)), body(text("action", 1, kNameMax))})));
	out.push_back(screen(human("reactions", "unmap", "DELETE", "/v1/admin/reaction-mappings/:emoji", "足した割り当てを外す", {in_path("emoji", 32)})));
	out.push_back(screen(read("reactions", "policies", "/v1/admin/reaction-action-policies", "動きごとの、子会社で使えるかと、要る権限")));
	out.push_back(screen(human("reactions", "set-policy", "PUT", "/v1/admin/reaction-action-policies", "動きごとの決まりを変える。null は初めの決まりに戻す",
		{body(text("action", 1, kNameMax)), body_optional(nullable(flag("subsidiary"))), body_optional(nullable(text("capability", 1, kNameMax)))})));
	out.push_back(screen(read("reactions", "skills", "/v1/admin/reaction-skill-workflows", "絵文字とスキルの割り当て、初めの割り当て、選べるスキル")));
	out.push_back(screen(human("reactions", "assign-skill", "PUT", "/v1/admin/reaction-skill-workflows", "絵文字にスキルを割り当てる",
		{body(text("emoji", 1, 32)), body(text("skill", 1, kNameMax)), body(choice("mode", {"inject", "headless"})), body_optional(text("args", 0, 200)), body_optional(text("model", 0, kNameMax)),
			body_optional(text("cwd", 0, 400)), body_optional(text("action", 0, kNameMax)), body_optional(text("label", 0, 80))})));
	out.push_back(screen(human("reactions", "unassign-skill", "DELETE", "/v1/admin/reaction-skill-workflows/:emoji", "スキルの割り当てを外す", {in_path("emoji", 32)})));
	out.push_back(screen(human("reactions", "add-presets", "POST", "/v1/admin/reaction-skill-workflows/presets", "初めの割り当てのうち、まだ無い物を足す")));
	out.push_back(screen(human("reactions", "rescan-skills", "POST", "/v1/skills/refresh", "選べるスキルの一覧を読み直す")));
	out.push_back(screen(human("reactions", "migrate", "POST", "/v1/reaction-workflow/migrate-builtin", "組み込みの割り当てを、スキルの割り当てに書き出す")));
}

void add_jobs(std::vector<Operation>& out) {
	out.push_back(screen(human("jobs", "set-agent", "PUT", "/v1/admin/cron-jobs/:name/agent", "定時ジョブの宛先を変える。空は動かさない",
		{in_path("name", 100), body(described(text("agent", 0, 20), "dots・duet・muse・grok・gemini か、空"))})));
	out.push_back(screen(read("jobs", "limit", "/v1/admin/cron-jobs-agent-fallback", "指令が受け取られない時に、失敗にするまでの分")));
	out.push_back(screen(human("jobs", "set-limit", "PUT", "/v1/admin/cron-jobs-agent-fallback", "指令が受け取られない時に、失敗にするまでの分を変える", {body(integer("minutes", 1, 10'080))})));
}

void add_issue_webhook(std::vector<Operation>& out) {
	out.push_back(screen(read("issue-webhook", "status", "/v1/admin/github", "GitHub の Issue から作業を始める設定。受け取りの秘密は、あるかどうかだけ")));
	out.push_back(screen(human("issue-webhook", "issue", "PUT", "/v1/admin/github/webhook-secret", "受け取りの秘密を作る。値はこの答えにだけ出る", {body_optional(text("repo", 3, 200))})));
	out.push_back(screen(human("issue-webhook", "clear", "DELETE", "/v1/admin/github/webhook-secret", "受け取りの秘密を消す", {query(text("repo", 3, 200))})));
}

void add_relays(std::vector<Operation>& out) {
	out.push_back(screen(read("line-relay", "channels", "/v1/admin/line-webhook/channels", "LINE のチャネル。秘密は、あるかどうかだけ")));
	out.push_back(screen(read("line-relay", "services", "/v1/admin/line-webhook/services", "LINE の発言を回すサービス")));
	out.push_back(screen(read("line-relay", "links", "/v1/admin/line-webhook/links", "LINE のトークとサービスの紐付け")));
	out.push_back(screen(human("line-relay", "clear-channel-secret", "DELETE", "/v1/admin/line-webhook/channels/:channel/secrets/:field", "チャネルの秘密を消す", {in_path("channel"), in_path("field", kNameMax)})));
	out.push_back(screen(human("line-relay", "clear-relay-token", "DELETE", "/v1/admin/line-webhook/services/:service/relay-token", "サービスの中継トークンを消す", {in_path("service")})));
	out.push_back(screen(human("line-relay", "issue-push-token", "POST", "/v1/admin/line-webhook/services/:service/push-token", "サービスから LINE へ送るためのトークンを作る。値はこの答えにだけ出る", {in_path("service")})));
	out.push_back(screen(human("line-relay", "clear-push-token", "DELETE", "/v1/admin/line-webhook/services/:service/push-token", "サービスから LINE へ送るためのトークンを消す", {in_path("service")})));
	out.push_back(screen(human("line-relay", "switch-push", "PUT", "/v1/admin/line-webhook/services/:service/push-enabled", "サービスから LINE への送信を入れる・切る", {in_path("service"), body(flag("enabled"))})));
	out.push_back(screen(human("line-relay", "set-keywords", "PUT", "/v1/admin/line-webhook/services/:service/keywords", "サービスの呼びかけの言葉を入れ替える", {in_path("service"), body(texts("keywords", 0, 100, 200))})));
	out.push_back(screen(human("line-relay", "set-default", "PUT", "/v1/admin/line-webhook/links/:id/default", "そのトークの、ふだんの相手にする", {in_path("id", 15)})));
	out.push_back(screen(human("line-relay", "unlink", "DELETE", "/v1/admin/line-webhook/links/:id", "トークとサービスの紐付けを解く", {in_path("id", 15)})));
	out.push_back(screen(read("discord-relay", "targets", "/v1/admin/discord-chat-relay/targets", "Discord の発言を回すサービス。トークンは、あるかどうかだけ")));
	out.push_back(screen(human("discord-relay", "clear-token", "DELETE", "/v1/admin/discord-chat-relay/targets/:target/secrets/:field", "サービスの中継トークンを消す", {in_path("target"), in_path("field", kNameMax)})));
}

//決まった間隔か出来事で動く決まり (共通ルールの rules.* とは別の物)
void add_chat_rules(std::vector<Operation>& out) {
	const auto fields = [](bool all) {
		const auto put = [all](Field field) { return all ? body(std::move(field)) : body_optional(std::move(field)); };
		return std::vector<Input>{body_optional(nullable(text("description", 0, 1000))), put(choice("trigger_type", {"tick", "event"})), body_optional(nullable(integer("tick_sec", 5, 86'400))),
			body_optional(nullable(text("event_kind", 1, 100))), put(text("instructions", 1, 4000)), body_optional(nullable(text("target", 1, 100))), body_optional(integer("cooldown_sec", 0, 86'400)),
			body_optional(nullable(text("subsidiary_id", 1, kNameMax)))};
	};
	const auto with = [](std::vector<Input> first, std::vector<Input> rest) {
		for (auto& one : rest) first.push_back(std::move(one));
		return first;
	};
	out.push_back(screen(read("chat-rules", "list", "/v1/rules", "間隔か出来事で動くルールの一覧", {query(text("subsidiary_id", 1, kNameMax)), query(choice("head_office", {"1"}))})));
	out.push_back(screen(read("chat-rules", "event-kinds", "/v1/rules/event-kinds", "きっかけに選べる出来事")));
	out.push_back(screen(read("chat-rules", "log", "/v1/rules/log", "ルールを足した・直した・外した記録", {limit(200)})));
	out.push_back(screen(read("chat-rules", "versions", "/v1/rules/:id/versions", "ルール 1 件の版", {in_path("id", kNameMax)})));
	out.push_back(screen(human("chat-rules", "create", "PUT", "/v1/rules", "ルールを足す", with({body(text("id", 1, kNameMax)), body_optional(flag("enabled"))}, fields(true)))));
	out.push_back(screen(human("chat-rules", "edit", "PATCH", "/v1/rules/:id", "ルールを直す。新しい版になる", with({in_path("id", kNameMax), body_optional(integer("expected_revision", 1, 1'000'000'000))}, fields(false)))));
	out.push_back(screen(human("chat-rules", "toggle", "POST", "/v1/rules/:id/toggle", "ルールの入と切を入れ替える", {in_path("id", kNameMax)})));
	out.push_back(screen(human("chat-rules", "rollback", "POST", "/v1/rules/:id/rollback", "前の版の中身に戻す。新しい版になる",
		{in_path("id", kNameMax), body(integer("expected_revision", 1, 1'000'000'000)), body(integer("to_revision", 1, 1'000'000'000))})));
	out.push_back(screen(human("chat-rules", "remove", "DELETE", "/v1/rules/:id", "ルールを外す", {in_path("id", kNameMax), body_optional(text("reason", 0, kTextMax))})));
}

void add_knowledge(std::vector<Operation>& out) {
	out.push_back(screen(read("knowledge", "channels", "/v1/admin/knowledge-channels", "記事を受ける場所と、自動で取り込むか")));
	out.push_back(screen(human("knowledge", "watch", "POST", "/v1/admin/knowledge-channels", "記事を受ける場所を足す・外す", {body(text("target", 1, 500)), body(flag("enabled"))})));
	out.push_back(screen(human("knowledge", "auto-receive", "PUT", "/v1/admin/knowledge-channels/auto-receive", "受ける場所の投稿を自動で取り込むか", {body(flag("enabled"))})));
	out.push_back(screen(human("knowledge", "resend", "POST", "/v1/knowledge-flow/deliveries/:id/retry", "届かなかった知らせを送り直す", {in_path("id", 20)})));
}

} // namespace

void add_screens_settings(std::vector<Operation>& out) {
	add_integrations(out);
	add_nexus_settings(out);
	add_reactions(out);
	add_jobs(out);
	add_issue_webhook(out);
	add_relays(out);
	add_chat_rules(out);
	add_knowledge(out);
	out.push_back(screen(read("setup", "guide", "/v1/setup", "AI の道具に入れる、スキルと設定の中身", {query(choice("provider", {"claude-code", "gemini-cli", "codex-cli"})), query(text("repo_path", 1, 1000))})));
}

} // namespace concordia::interfaces
