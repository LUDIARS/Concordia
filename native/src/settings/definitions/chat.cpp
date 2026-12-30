// Domain: configuration
// 設定の登録簿の項目: Discord と Slack (TS 版 src/config/settings/definitions/chat.ts の写し)。
// 項目を足す・変えるときはここを直し、ほかの矛盾は registry.cpp の validate が起動時に弾く。
#include "settings/definitions/definitions.hpp"

namespace concordia::settings {

using namespace std::string_view_literals;

std::vector<SettingDefinition> discord_settings() {
	return {
		{
			.key = "discord.release_notify_channel_id"sv, .section = SettingSection::Discord,
			.label = "リリース通知チャンネル"sv,
			.description = "Revisor が公開した Release を Concordia Bot で通知する専用 Discord チャンネル ID。デプロイ・セッション通知チャンネルとは共用しない。"sv,
			.kind = SettingKind::String, .db_key = "release_notify_channel_id"sv, .db_store = SettingStore::Discord, .editable = true,
		},
		//AI プレイテスト感想 (Ingenium ingenium playtest、spec/feature/playtest-review-notify.md) の投稿先。
		{
			.key = "discord.playtest_notify_channel_id"sv, .section = SettingSection::Discord,
			.label = "AI プレイテスト通知チャンネル"sv,
			.description = "Ingenium の AI プレイテスト感想 (良い点・悪い点) を Concordia Bot で投稿する本社の Discord チャンネル ID。未設定なら Discord へは投稿しない。"sv,
			.kind = SettingKind::String, .db_key = "playtest_notify_channel_id"sv, .db_store = SettingStore::Discord, .editable = true,
		},
		{
			.key = "discord.deploy_notify_channel_id"sv, .section = SettingSection::Discord,
			.label = "デプロイ通知チャンネル"sv,
			.description = "service.deployed の cc-channel 配送だけに使う専用 Discord チャンネル ID。セッション通知チャンネルとは共用しない。"sv,
			.kind = SettingKind::String, .db_key = "deploy_notify_channel_id"sv, .db_store = SettingStore::Discord, .editable = true,
		},
		//バグバウンティの権限者への知らせ (仕分けの失敗・再審・Actio done・hotfix の失敗、spec/feature/bug-bounty.md §5-§7)。
		{
			.key = "discord.bounty_authority_channel_id"sv, .section = SettingSection::Discord,
			.label = "バグバウンティの権限者チャンネル"sv,
			.description = "バグ報告で人の判断が要るとき (仕分けの 3 回失敗・再審の申し出・Actio タスクの done・hotfix の失敗) に知らせる本社の Discord チャンネル ID。未設定なら知らせず WebUI の一覧にだけ出る。"sv,
			.kind = SettingKind::String, .db_key = "bounty_authority_channel_id"sv, .db_store = SettingStore::Discord, .editable = true,
		},
		{
			.key = "discord.enabled"sv, .section = SettingSection::Discord,
			.label = "Discord bot を有効化"sv,
			.description = "OFF にすると bot を起動しない。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_DISCORD_ENABLED"sv, .db_key = "conn_enabled"sv, .default_value = false, .editable = true,
		},
		{
			.key = "discord.token"sv, .section = SettingSection::Discord,
			.label = "Bot トークン"sv,
			.description = "Discord bot token。 DB へは暗号化して保存し、 API には実値を返さない。"sv,
			.kind = SettingKind::Secret, .env_name = "CONCORDIA_DISCORD_TOKEN"sv, .db_key = "conn_token_enc"sv, .editable = true,
		},
		{
			.key = "discord.guild_id"sv, .section = SettingSection::Discord,
			.label = "Guild ID"sv,
			.description = "運用対象のサーバ (guild) ID。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_DISCORD_GUILD_ID"sv, .db_key = "conn_guild_id"sv, .editable = true,
		},
		{
			.key = "discord.application_id"sv, .section = SettingSection::Discord,
			.label = "Application ID"sv,
			.description = "スラッシュコマンド登録に使う application ID。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_DISCORD_APPLICATION_ID"sv, .db_key = "conn_application_id"sv, .editable = true,
		},
		{
			.key = "discord.permission_requests_enabled"sv, .section = SettingSection::Discord,
			.label = "権限確認を Discord へ流す"sv,
			.description = "セッションの permission 要求を Discord に投稿するか。 OFF だと通知が出ない。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_DISCORD_PERMISSION_REQUESTS_ENABLED"sv, .db_key = "conn_permission_requests_enabled"sv,
			.default_value = false, .editable = true,
		},
		{
			.key = "discord.message_optimization_enabled"sv, .section = SettingSection::Discord,
			.label = "メッセージ最適化"sv,
			.description = "投稿の分割・圧縮を行うか。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_DISCORD_MESSAGE_OPTIMIZATION_ENABLED"sv, .db_key = "conn_message_optimization_enabled"sv,
			.default_value = true, .editable = true,
		},
		{
			.key = "discord.forum_mode"sv, .section = SettingSection::Discord,
			.label = "フォーラムモード"sv,
			.description = "セッションをフォーラム投稿として扱うレイアウト移行フラグ。 誤操作を避けるため env 専用 (接続 UI から切り替えない)。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_DISCORD_FORUM_MODE"sv, .default_value = false,
		},
		{
			.key = "discord.embedded"sv, .section = SettingSection::Discord,
			.label = "bot を同一プロセスで動かす"sv,
			.description = "OFF なら別 worker プロセスで動かす。 変更には再起動が要る。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_DISCORD_EMBEDDED"sv, .default_value = true,
		},
		{
			.key = "discord.orphan_reconcile_dry_run"sv, .section = SettingSection::Discord,
			.label = "孤立チャンネル突合のドライラン"sv,
			.description = "sessions 行が無い Discord チャンネルを archive せず、対象だけをログへ出す。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_DISCORD_ORPHAN_RECONCILE_DRY_RUN"sv, .default_value = false,
		},
		{
			.key = "discord.subsidiary_autostart"sv, .section = SettingSection::Discord,
			.label = "子会社 bot の自動起動"sv,
			.description = "出張先 (子会社) bot を boot 時に起動するか。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_DISCORD_SUBSIDIARY_AUTOSTART"sv, .default_value = false,
		},
		{
			.key = "discord.forum_webhook_name"sv, .section = SettingSection::Discord,
			.label = "フォーラム webhook 名"sv,
			.description = "フォーラム投稿に使う webhook の表示名。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_DISCORD_FORUM_WEBHOOK_NAME"sv,
		},
		{
			.key = "discord.forum_webhook_avatar_url"sv, .section = SettingSection::Discord,
			.label = "フォーラム webhook アバター"sv,
			.description = "フォーラム投稿 webhook のアバター画像 URL。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_DISCORD_FORUM_WEBHOOK_AVATAR_URL"sv,
		},
		{
			.key = "discord.webhook_send_timeout_ms"sv, .section = SettingSection::Discord,
			.label = "webhook 送信タイムアウト (ms)"sv,
			.description = "webhook 送信を打ち切るまでの時間。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_DISCORD_WEBHOOK_SEND_TIMEOUT_MS"sv,
		},
		{
			.key = "discord.question_post_delay_ms"sv, .section = SettingSection::Discord,
			.label = "質問投稿の遅延 (ms)"sv,
			.description = "お伺い投稿をまとめるための待ち時間。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_QUESTION_POST_DELAY_MS"sv,
		},
	};
}

std::vector<SettingDefinition> slack_settings() {
	return {
		{
			.key = "slack.knowledge_scopes"sv, .section = SettingSection::Slack,
			.label = "記事を受け付けるチャンネル"sv,
			.description = "ワークスペースID/チャンネルIDをカンマ区切りで指定する。空欄なら記事を受け付けない。"sv,
			.kind = SettingKind::String, .env_name = "CC_KNOWLEDGE_SLACK_SCOPES"sv, .default_value = ""sv,
		},
		{
			.key = "slack.enabled"sv, .section = SettingSection::Slack,
			.label = "Slack bot を有効化"sv,
			.description = "OFF にすると bot を起動しない。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_SLACK_ENABLED"sv, .db_key = "enabled"sv, .default_value = false, .editable = true,
		},
		{
			.key = "slack.bot_token"sv, .section = SettingSection::Slack,
			.label = "Bot トークン (xoxb-)"sv,
			.description = "Slack bot token。 DB へは暗号化して保存し、 API には実値を返さない。"sv,
			.kind = SettingKind::Secret, .env_name = "CONCORDIA_SLACK_BOT_TOKEN"sv, .db_key = "bot_token_enc"sv, .editable = true,
		},
		{
			.key = "slack.app_token"sv, .section = SettingSection::Slack,
			.label = "App トークン (xapp-)"sv,
			.description = "Socket Mode 用の app token。 API には実値を返さない。"sv,
			.kind = SettingKind::Secret, .env_name = "CONCORDIA_SLACK_APP_TOKEN"sv, .db_key = "app_token_enc"sv, .editable = true,
		},
		{
			.key = "slack.channel_id"sv, .section = SettingSection::Slack,
			.label = "Hub チャンネル ID"sv,
			.description = "セッション一覧 Canvas を置く hub チャンネル。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_SLACK_CHANNEL_ID"sv, .db_key = "channel_id"sv, .editable = true,
		},
		{
			.key = "slack.archive_delay_min"sv, .section = SettingSection::Slack,
			.label = "チャンネル archive までの分"sv,
			.description = "セッション終了後、 専用チャンネルを archive するまでの待ち時間。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_SLACK_ARCHIVE_DELAY_MIN"sv, .default_value = std::int64_t{30},
		},
		{
			.key = "slack.working_idle_sec"sv, .section = SettingSection::Slack,
			.label = "作業中表示の idle 判定 (秒)"sv,
			.description = "この秒数更新が無ければ 「作業中」 表示を落とす。 最小 15。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_SLACK_WORKING_IDLE_SEC"sv, .default_value = std::int64_t{60},
		},
		{
			.key = "slack.cost_refresh_min"sv, .section = SettingSection::Slack,
			.label = "コスト再計算の間隔 (分)"sv,
			.description = "Slack へ出すコスト表示の更新間隔。 最小 10。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_SLACK_COST_REFRESH_MIN"sv, .default_value = std::int64_t{10},
		},
	};
}

} // namespace concordia::settings
