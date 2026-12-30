// Domain: configuration
// 設定の登録簿の項目: GLab-UnityHub・PowerShell 実行・Io の声・持ち主の識別 (TS 版 src/config/settings/definitions/glab-unity-hub・powershell・io-voice・owner-principal.ts の写し)。
// 項目を足す・変えるときはここを直し、ほかの矛盾は registry.cpp の validate が起動時に弾く。
#include "settings/definitions/definitions.hpp"

namespace concordia::settings {

using namespace std::string_view_literals;

std::vector<SettingDefinition> glab_unity_hub_settings() {
	return {
		{
			.key = "services.glab_unity_hub_guild_id"sv, .section = SettingSection::Services,
			.label = "GLab-UnityHub: GLab の guild id"sv,
			.description = "/glab-unity-token を受ける GLab の Discord サーバー。 未設定ならトークンを発行せず、 Hub も起動しない。 concordia.config.json の glabUnityHub.guildId より優先する。"sv,
			.kind = SettingKind::String, .env_name = "GLAB_UNITY_HUB_GUILD_ID"sv,
		},
		{
			.key = "services.glab_unity_hub_port"sv, .section = SettingSection::Services,
			.label = "GLab-UnityHub: 待受ポート"sv,
			.description = "Hub worker の loopback 待受ポート。 正本は Excubitor catalog (concordia-glab-unity-hub) で、 catalog の env から渡す。"sv,
			.kind = SettingKind::Integer, .env_name = "GLAB_UNITY_HUB_PORT"sv, .min_value = 1, .max_value = 65535,
		},
		{
			.key = "services.glab_unity_hub_allowed_countries"sv, .section = SettingSection::Services,
			.label = "GLab-UnityHub: 許可国"sv,
			.description = "CF-IPCountry で許可する国コード (カンマ区切り)。 既定 JP。 T1 (Tor) と XX (不明) は常に許可国外。"sv,
			.kind = SettingKind::String, .env_name = "GLAB_UNITY_HUB_ALLOWED_COUNTRIES"sv, .default_value = "JP"sv,
		},
		{
			.key = "services.glab_unity_hub_geo_policy"sv, .section = SettingSection::Services,
			.label = "GLab-UnityHub: 海外接続の扱い"sv,
			.description = "許可国外からの接続を block (4403 で切断) するか monitor (記録と通知だけ) にするか。 既定 block。"sv,
			.kind = SettingKind::Enum, .env_name = "GLAB_UNITY_HUB_GEO_POLICY"sv, .default_value = "block"sv, .enum_values = {"block"sv, "monitor"sv},
		},
		{
			.key = "services.glab_unity_hub_db_path"sv, .section = SettingSection::Services,
			.label = "GLab-UnityHub: DB ファイル"sv,
			.description = "トークン (ハッシュ)・監査・仕様下書きを置くモジュール所有の SQLite。 既定は Concordia DB と同じ場所の glab-unity-hub.sqlite。"sv,
			.kind = SettingKind::String, .env_name = "GLAB_UNITY_HUB_DB_PATH"sv,
		},
		{
			.key = "services.glab_unity_hub_portus_root"sv, .section = SettingSection::Services,
			.label = "GLab-UnityHub: Portus の場所"sv,
			.description = "@ludiars/portus が未導入のとき、 ビルド済み Portus checkout (dist/http, dist/ws) を読む場所。"sv,
			.kind = SettingKind::String, .env_name = "GLAB_UNITY_HUB_PORTUS_ROOT"sv,
		},
	};
}

std::vector<SettingDefinition> powershell_settings() {
	return {
		{
			.key = "workflow.powershell_operator_ids"sv, .section = SettingSection::Workflow,
			.label = "PowerShell 実行: 実行者の Discord ユーザ ID"sv,
			.description = "/powershell と 👈 🙏 を実行できる本社の Discord ユーザ ID (カンマ区切り)。 社員名簿の執行役員でもある必要がある。 未設定なら誰も実行できない。 反映は再起動。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_POWERSHELL_OPERATOR_IDS"sv,
		},
		{
			.key = "workflow.powershell_cwd"sv, .section = SettingSection::Workflow,
			.label = "PowerShell 実行: 作業フォルダ"sv,
			.description = "コマンドを実行するフォルダ。 未指定なら Cc の workspace root。 存在しなければ実行しない。 反映は再起動。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_POWERSHELL_CWD"sv,
		},
		{
			.key = "workflow.powershell_timeout_sec"sv, .section = SettingSection::Workflow,
			.label = "PowerShell 実行: 時間制限 (秒)"sv,
			.description = "超えたらプロセスツリーごと停止する (1〜600、既定 60)。 反映は再起動。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_POWERSHELL_TIMEOUT_SEC"sv, .default_value = std::int64_t{60}, .min_value = 1, .max_value = 600,
		},
	};
}

std::vector<SettingDefinition> io_voice_settings() {
	return {
		{
			.key = "services.io_voice_mode"sv, .section = SettingSection::Services,
			.label = "Io の声の中継"sv,
			.description = "embedded で /voice 画面と Io への中継 (/v1/io/*) を有効にする。 反映は再起動。"sv,
			.kind = SettingKind::Enum, .env_name = "CONCORDIA_IO_VOICE_MODE"sv, .default_value = "off"sv, .enum_values = {"embedded"sv, "off"sv},
		},
		{
			.key = "services.io_url"sv, .section = SettingSection::Services,
			.label = "Io の接続先"sv,
			.description = "Excubitor が Io の provides から供給する loopback の http URL。"sv,
			.kind = SettingKind::String, .env_name = "IO_URL"sv,
		},
	};
}

std::vector<SettingDefinition> owner_principal_settings() {
	return {
		{
			.key = "management.owner_discord_ids"sv, .section = SettingSection::Management,
			.label = "持ち主: Discord ユーザ ID"sv,
			.description = "この Cc の持ち主の Discord ユーザ ID (カンマ区切り)。 起動・運用操作・マージ・ツールの許可・AI の質問への回答は持ち主だけが行える。 未設定なら誰も操作できない。 反映は再起動。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_OWNER_DISCORD_IDS"sv,
		},
		{
			.key = "management.owner_slack_ids"sv, .section = SettingSection::Management,
			.label = "持ち主: Slack ユーザ ID"sv,
			.description = "この Cc の持ち主の Slack ユーザ ID (カンマ区切り)。 Discord の持ち主とは別に指定する。 未設定なら Slack からは誰も操作できない。 反映は再起動。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_OWNER_SLACK_IDS"sv,
		},
		{
			.key = "management.trusted_input_discord_ids"sv, .section = SettingSection::Management,
			.label = "持ち主が許した相手: Discord ユーザ ID"sv,
			.description = "持ち主が許した相手の Discord ユーザ ID (カンマ区切り)。 保留を飛ばせるのは組織の API キーで動くセッションへの入力だけで、 持ち主の個人契約のセッションへの入力は保留して持ち主が採る。 起動・承認・回答・操作はできない。 反映は再起動。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_TRUSTED_INPUT_DISCORD_IDS"sv,
		},
		{
			.key = "management.trusted_input_slack_ids"sv, .section = SettingSection::Management,
			.label = "持ち主が許した相手: Slack ユーザ ID"sv,
			.description = "持ち主が許した相手の Slack ユーザ ID (カンマ区切り)。 保留を飛ばせるのは組織の API キーで動くセッションへの入力だけで、 持ち主の個人契約のセッションへの入力は保留して持ち主が採る。 起動・承認・回答・操作はできない。 反映は再起動。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_TRUSTED_INPUT_SLACK_IDS"sv,
		},
	};
}

} // namespace concordia::settings
