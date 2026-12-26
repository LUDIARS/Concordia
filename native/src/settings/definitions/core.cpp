// Domain: configuration
// 設定の登録簿の項目: 本体とワークスペース (TS 版 src/config/settings/definitions/core.ts の写し)。
// 項目を足す・変えるときはここを直し、ほかの矛盾は registry.cpp の validate が起動時に弾く。
#include "settings/definitions/definitions.hpp"

namespace concordia::settings {

using namespace std::string_view_literals;

std::vector<SettingDefinition> core_settings() {
	return {
		{
			.key = "core.host"sv, .section = SettingSection::Core,
			.label = "bind ホスト"sv,
			.description = "HTTP API の待ち受けアドレス。 loopback 以外にすると信頼境界が変わる。 変更には再起動が要る。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_HOST"sv, .default_value = "127.0.0.1"sv,
		},
		{
			.key = "core.web_public_host"sv, .section = SettingSection::Core,
			.label = "公開ホスト (SSO)"sv,
			.description = "この Host で届いた要求に Cernere の企業セッションを求める (spec/feature/web-sso.md)。 未設定なら無効で従来どおり。 設定時は CERNERE_URL と CONCORDIA_CERNERE_PROJECT_KEY / CLIENT_ID / CLIENT_SECRET が揃わないと起動しない。 変更には再起動が要る。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_WEB_PUBLIC_HOST"sv,
		},
		{
			.key = "core.port"sv, .section = SettingSection::Core,
			.label = "bind ポート"sv,
			.description = "HTTP API の待ち受けポート。 正本は Excubitor catalog。 変更には再起動が要る。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_PORT"sv, .default_value = std::int64_t{11111},
		},
		{
			.key = "core.db_path"sv, .section = SettingSection::Core,
			.label = "DB パス"sv,
			.description = "SQLite の配置。 既定はサービス cwd 直下の concordia.db。 変更には再起動が要る。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_DB_PATH"sv,
		},
		{
			.key = "core.secret_key"sv, .section = SettingSection::Core,
			.label = "秘密鍵 (secret-box)"sv,
			.description = "DB に保存するトークンの暗号化鍵。 未設定だと token を暗号化保存できない。"sv,
			.kind = SettingKind::Secret, .env_name = "CONCORDIA_SECRET_KEY"sv,
		},
		{
			.key = "core.widget_caller_token"sv, .section = SettingSection::Core,
			.label = "ウィジェット呼び出し元トークン"sv,
			.description = "本人の iPhone ウィジェット向けブリッジ (concordia-widget-bridge) が /v1/owner-entry/* と source=owner-widget の inject に添える共有秘密 (32 文字以上)。 Excubitor の Vault から環境変数で注入する。 起動時に取り出して env から消し、子プロセスへ引き継がない。 未設定ならウィジェット入口の要求をすべて拒否する (fail-closed)。"sv,
			.kind = SettingKind::Secret, .env_name = "CONCORDIA_WIDGET_CALLER_TOKEN"sv,
		},
		{
			.key = "core.owner_stamp_token"sv, .section = SettingSection::Core,
			.label = "本人の端末印トークン"sv,
			.description = "持ち主が端末で直接開いたセッションを Lictor が POST /v1/sessions で登録するときに添える共有秘密 (x-concordia-owner-stamp、32 文字以上)。 起動時に取り出して env から消し、子プロセスへ引き継がない。 未設定なら端末印をすべて拒否する (fail-closed)。"sv,
			.kind = SettingKind::Secret, .env_name = "CONCORDIA_OWNER_STAMP"sv,
		},
		{
			.key = "core.spawn_default_cwd"sv, .section = SettingSection::Core,
			.label = "spawn 既定 cwd"sv,
			.description = "/v1/spawn で cwd 省略時に使う作業ディレクトリ。 未設定なら spawn は fail-closed で拒否する。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_SPAWN_DEFAULT_CWD"sv,
		},
		{
			.key = "core.spawn_token_path"sv, .section = SettingSection::Core,
			.label = "spawn token ファイル"sv,
			.description = "spawn token の置き場。 docker / systemd で volume 分離するとき上書きする。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_SPAWN_TOKEN_PATH"sv,
		},
		{
			.key = "core.restart_dry_run"sv, .section = SettingSection::Core,
			.label = "再起動 dry-run"sv,
			.description = "1 のとき POST /v1/admin/restart が実際の spawn / exit を行わない (テスト用)。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_RESTART_DRY_RUN"sv, .default_value = false,
		},
	};
}

std::vector<SettingDefinition> workspace_settings() {
	return {
		{
			.key = "workspace.roots"sv, .section = SettingSection::Workspace,
			.label = "ワークスペースルート"sv,
			.description = "ローカルクローンを並べた親ディレクトリの一覧。 先頭がプライマリ。 Work ページの repo 走査と Memoria 解決の対象。"sv,
			.kind = SettingKind::StringList, .env_name = "CONCORDIA_WORKSPACE_ROOTS"sv, .db_key = "admin.workspace_roots"sv,
			.default_value = std::vector<std::string_view>{}, .editable = true,
		},
		{
			.key = "workspace.primary_root"sv, .section = SettingSection::Workspace,
			.label = "プライマリルート (旧キー)"sv,
			.description = "単一ルート時代の後方互換キー。 ワークスペースルート一覧が空のときだけ参照される。 通常は一覧側を編集する。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_WORKSPACE_ROOT"sv, .db_key = "admin.workspace_root"sv, .editable = true,
		},
		{
			.key = "workspace.consult_root"sv, .section = SettingSection::Workspace,
			.label = "相談用ワークスペースルート"sv,
			.description = "プロジェクトを持たない相談部署の作業ディレクトリの親 (tech-consultation.md §6)。 役職ごとのフォルダと相談専用の Claude 設定フォルダ (.claude-config) を置く。未設定なら E:/Document/Consult (Concordia の 2 つ上の Consult)。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CONSULT_WORKSPACE_ROOT"sv,
		},
		{
			.key = "workspace.consult_opus_template"sv, .section = SettingSection::Workspace,
			.label = "相談の Opus テンプレート"sv,
			.description = "エンジニア・企画・不明の役職の相談を起動するテンプレート名 (tech-consultation.md §6)。 未設定なら opus。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CONSULT_OPUS_TEMPLATE"sv, .default_value = "opus"sv,
		},
		{
			.key = "workspace.consult_astra_template"sv, .section = SettingSection::Workspace,
			.label = "相談の Astra テンプレート"sv,
			.description = "全役職の相談を標準起動する Astra テンプレート名 (tech-consultation.md §6)。 未設定なら astra-mid。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CONSULT_ASTRA_TEMPLATE"sv, .default_value = "astra-mid"sv,
		},
		{
			.key = "workspace.confidential_terms_file"sv, .section = SettingSection::Workspace,
			.label = "秘匿語の辞書ファイル"sv,
			.description = "相談の後始末で公開候補から除く秘匿語の辞書 (JSON)。 未設定ならプライマリルートの .claude/state/confidential-terms.json。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CONFIDENTIAL_TERMS_FILE"sv,
		},
		{
			.key = "workspace.ludiars_root"sv, .section = SettingSection::Workspace,
			.label = "LUDIARS_ROOT (注入 env)"sv,
			.description = "Excubitor が spawn 時に注入するワークスペースルート。 ワークスペースルート未設定時の既定になる。 サービス側からは変更できない。"sv,
			.kind = SettingKind::String, .env_name = "LUDIARS_ROOT"sv,
		},
		{
			.key = "workspace.github_org"sv, .section = SettingSection::Workspace,
			.label = "GitHub Organization"sv,
			.description = "PR / repo 操作の owner 解決に使う Organization 名。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_GITHUB_ORG"sv, .db_key = "admin.github_org"sv, .editable = true,
		},
		{
			.key = "workspace.commit_forbidden_roots"sv, .section = SettingSection::Workspace,
			.label = "コミット禁止ルート"sv,
			.description = "委託先がコミットしてはいけないディレクトリ (`;` 区切り)。 共有 checkout の保護に使う。"sv,
			.kind = SettingKind::StringList, .env_name = "CONCORDIA_COMMIT_FORBIDDEN_ROOTS"sv, .default_value = std::vector<std::string_view>{},
		},
		{
			.key = "workspace.direct_main_repos"sv, .section = SettingSection::Workspace,
			.label = "main 直接コミットのリポジトリ"sv,
			.description = "feature branch も PR も作らず main へ直接コミットするリポジトリ (`;` 区切り)。 Villa 等の共有表示面。"sv,
			.kind = SettingKind::StringList, .env_name = "CONCORDIA_DIRECT_MAIN_REPOS"sv, .default_value = std::vector<std::string_view>{},
		},
		{
			.key = "workspace.castra_cwd"sv, .section = SettingSection::Workspace,
			.label = "Castra cwd 明示指定"sv,
			.description = "ワークスペースルート自体を Session cwd として許すときの明示指定。 通常は未設定。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_CASTRA_CWD"sv,
		},
		{
			.key = "workspace.attachment_enforce"sv, .section = SettingSection::Workspace,
			.label = "添付パス許可の強制"sv,
			.description = "許可ルート外の添付を実際に遮断するか。 OFF にすると拒否理由を記録するだけで遮断しない (audit のみ)。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_ATTACHMENT_ENFORCE"sv, .default_value = true,
		},
		{
			.key = "workspace.attachment_roots"sv, .section = SettingSection::Workspace,
			.label = "添付の追加許可ルート"sv,
			.description = "ワークスペースルートと temp に加えて添付を許可するディレクトリ (`;` 区切り)。"sv,
			.kind = SettingKind::StringList, .env_name = "CONCORDIA_ATTACHMENT_ROOTS"sv, .default_value = std::vector<std::string_view>{},
		},
		{
			.key = "workspace.session_logs_dir"sv, .section = SettingSection::Workspace,
			.label = "セッションログ置き場"sv,
			.description = "作業ログ (transcript) の読み出し元ディレクトリ。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_SESSION_LOGS_DIR"sv,
		},
		{
			.key = "workspace.log_archive_dir"sv, .section = SettingSection::Workspace,
			.label = "ログ退避先"sv,
			.description = "保持期間を過ぎたログ行を刈る前に zip で退避する先。 未設定なら DB と同じ場所の log-archive。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_LOG_ARCHIVE_DIR"sv,
		},
	};
}

} // namespace concordia::settings
