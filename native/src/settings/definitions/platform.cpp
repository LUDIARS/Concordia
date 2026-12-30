// Domain: configuration
// 設定の登録簿の項目: 兄弟サービス・observability・ログ・キャッシュ (TS 版 src/config/settings/definitions/platform.ts の写し)。
// 項目を足す・変えるときはここを直し、ほかの矛盾は registry.cpp の validate が起動時に弾く。
#include "settings/definitions/definitions.hpp"

namespace concordia::settings {

using namespace std::string_view_literals;

std::vector<SettingDefinition> service_settings() {
	return {
		{
			.key = "workflow.project_work_actions"sv, .section = SettingSection::Workflow,
			.label = "作業投稿の振り分け設定ファイル"sv,
			.description = "Discord の投稿先・役割とプロジェクトの作業受付を対応付ける JSON ファイル。未指定なら受付対象は空。"sv,
			.kind = SettingKind::String, .env_name = "CC_PROJECT_WORK_ACTIONS"sv,
		},
		{
			.key = "services.canalis_bin"sv, .section = SettingSection::Services,
			.label = "Canalis の実行ファイル"sv,
			.description = "Notion の本文確認で使う Canalis C++ 版の実行ファイル。未指定なら bootstrap が入れた .cache/canalis/<tag>/ のものを使う (spec/setup/notion-canalis.md)。"sv,
			.kind = SettingKind::String, .env_name = "CANALIS_BIN"sv,
		},
		{
			.key = "services.grok_home"sv, .section = SettingSection::Services,
			.label = "Grok のデータフォルダ"sv,
			.description = "利用量の集計で logs/unified.jsonl を読む場所。未指定時はホームフォルダ内の .grok を使う。"sv,
			.kind = SettingKind::String, .env_name = "GROK_HOME"sv,
		},
		{
			.key = "services.excubitor_runtime_config"sv, .section = SettingSection::Services,
			.label = "Excubitor 注入設定"sv,
			.description = "Excubitorが注入するサービス実行時設定。Actio接続設定等の秘匿情報を含むため、設定有無のみ表示する。変更はExcubitor側で行う。"sv,
			.kind = SettingKind::Secret, .env_name = "EXCUBITOR_SERVICE_CONFIG_JSON"sv,
		},
		{
			.key = "services.actio_chat_shared_secret"sv, .section = SettingSection::Services,
			.label = "Actio チャット共有秘密"sv,
			.description = "Actio とのチャット連携の共有秘密。 通常は Excubitor 注入設定の actioChatSharedSecret から読む。 変更は Excubitor 側で行う。"sv,
			.kind = SettingKind::Secret, .env_name = "ACTIO_CHAT_SHARED_SECRET"sv,
		},
		{
			.key = "services.actio_chat_destinations"sv, .section = SettingSection::Services,
			.label = "Actio チャット宛先"sv,
			.description = "チームごとの Actio チャット宛先 (teamId / subsidiaryId / workspaceId) の JSON 配列。 通常は Excubitor 注入設定の actioChatDestinations から読む。"sv,
			.kind = SettingKind::Secret, .env_name = "CONCORDIA_ACTIO_CHAT_DESTINATIONS"sv,
		},
		{
			.key = "services.tabula_url"sv, .section = SettingSection::Services,
			.label = "Tabula の接続先"sv,
			.description = "技術相談の公開候補を投稿する Tabula の URL。 未設定なら公開ボタンを出さず、 理由を候補に添える。"sv,
			.kind = SettingKind::String, .db_key = "services.tabula_url"sv, .editable = true,
			.pattern = StringPattern{R"re(^https?://)re"sv, "http:// または https:// で始まる URL"sv, is_http_url_prefix},
		},
		{
			.key = "services.tabula_import_token"sv, .section = SettingSection::Services,
			.label = "Tabula 取り込みトークン"sv,
			.description = "Tabula の TABULA_IMPORT_TOKEN と同じ値。 schema_meta は secret-box で暗号化して保存され、 API には実値を返さない。"sv,
			.kind = SettingKind::Secret, .db_key = "services.tabula_import_token"sv, .editable = true,
		},
		{
			.key = "services.voluptas_url"sv, .section = SettingSection::Services,
			.label = "Voluptas の接続先"sv,
			.description = "Muse の試遊結果を保存する Voluptas の URL (LAN 内)。 POST /api/ai-playtests/reviews を呼ぶ。 未設定なら保存せず告知だけ行う。"sv,
			.kind = SettingKind::String, .db_key = "services.voluptas_url"sv, .editable = true,
			.pattern = StringPattern{R"re(^https?://)re"sv, "http:// または https:// で始まる URL"sv, is_http_url_prefix},
		},
		{
			.key = "services.voluptas_ai_playtest_token"sv, .section = SettingSection::Services,
			.label = "Voluptas AI プレイテスト保存トークン"sv,
			.description = "Voluptas の VOLUPTAS_AI_PLAYTEST_TOKEN と同じ値 (Authorization: Bearer で送る)。 schema_meta は secret-box で暗号化して保存され、 API には実値を返さない。 消すと保存を止めて告知だけになる。"sv,
			.kind = SettingKind::Secret, .db_key = "services.voluptas_ai_playtest_token"sv, .editable = true,
		},
		{
			.key = "services.google_drive_service_account"sv, .section = SettingSection::Services,
			.label = "Google Drive サービスアカウント鍵"sv,
			.description = "技術相談のファイル受け渡しに使うサービスアカウントの鍵 (JSON をそのまま貼る)。 相談者は自分の Drive のフォルダをこのアカウントのメールアドレスへ編集者で共有する。 schema_meta は secret-box で暗号化して保存され、 API には実値を返さない。 未設定なら受け渡しを使わない。"sv,
			.kind = SettingKind::Secret, .db_key = "services.google_drive_service_account"sv, .editable = true,
		},
		{
			.key = "services.chat_knowledge_public_projects"sv, .section = SettingSection::Services,
			.label = "巡回チャットの知識で公開とするプロジェクト"sv,
			.description = "1 行 1 件の略称かプロジェクト名。 ここに載せたプロジェクトの README・spec・マージの断片だけを子会社・公開の宛先でも使う。 載っていないもの (非公開・判断できないもの) と MELPOT 所属・Notion は本社の宛先だけで使う。"sv,
			.kind = SettingKind::StringList, .db_key = "services.chat_knowledge_public_projects"sv, .editable = true,
		},
		{
			.key = "services.notion_map_roots"sv, .section = SettingSection::Services,
			.label = "Notion 記事マップの起点ページ"sv,
			.description = "1 行 1 件。 先頭は 32 桁のページ ID か公開ページの URL、 後ろの名前は注記。 起点から子ページ・子データベースを下ってクロールする。 公開ページは URL (*.notion.site) を先頭に書けばクロールで読む。 それ以外は claude.ai の Notion コネクタ (MCP) で読む。 未設定なら既定の起点 (ゲーム開発攻略ページと各学年の授業資料)。"sv,
			.kind = SettingKind::StringList, .db_key = "services.notion_map_roots"sv,
			.default_value = std::vector<std::string_view>{"37ee328c2b5b4a488bbb35f02f34f2ca ゲーム開発攻略ページ"sv, "bb17fed985ee4be19e3625cc1114f251 21生用授業資料"sv, "e11059a2b8fb479ebf233e4aa3f1cd2c 22生用授業資料 - Aクラス"sv, "3e9b26127f224484bf4d67cb7e15eaa2 22生向け共通資料"sv, "198b1fb8a3b9434d8aa9b538a63b85c0 23生向け 2年次授業資料"sv, "1b439cbfbab980e18dc2f3e12b44d1d1 24生向け 2年次授業資料"sv, "1f739cbfbab980c3a6d1f4afa84f372a 過去の授業資料一覧"sv, "30339cbfbab980628cffeb15969a1b19 25生"sv},
			.editable = true, .validate_items = validate_notion_roots,
		},
		{
			.key = "services.notion_map_exclude"sv, .section = SettingSection::Services,
			.label = "Notion 記事マップの除外語 (追加)"sv,
			.description = "1 行 1 語。 題名やパスにこの語を含むページとその配下は読まない (保存もしない)。 「個人ページ」「チーム」「タスクリスト」「チームテンプレート」は常に除外する。"sv,
			.kind = SettingKind::StringList, .db_key = "services.notion_map_exclude"sv, .editable = true,
		},
		{
			.key = "services.notion_map_max_depth"sv, .section = SettingSection::Services,
			.label = "Notion 記事マップの深さの上限"sv,
			.description = "起点を 0 として下る段数。"sv,
			.kind = SettingKind::Integer, .db_key = "services.notion_map_max_depth"sv, .default_value = std::int64_t{6}, .editable = true, .min_value = 1,
			.max_value = 12,
		},
		{
			.key = "services.notion_map_max_pages"sv, .section = SettingSection::Services,
			.label = "Notion 記事マップの起点ごとのページ数の上限"sv,
			.description = "起点 1 つから読むページの数。 3 req/s の制限があるので、 増やすとクロールが長くなる。"sv,
			.kind = SettingKind::Integer, .db_key = "services.notion_map_max_pages"sv, .default_value = std::int64_t{400}, .editable = true, .min_value = 1,
			.max_value = 2000,
		},
		{
			.key = "services.notion_map_page_bytes"sv, .section = SettingSection::Services,
			.label = "Notion 記事マップのページごとの本文バイトの上限"sv,
			.description = "ページ 1 件から読む本文のバイト数。"sv,
			.kind = SettingKind::Integer, .db_key = "services.notion_map_page_bytes"sv, .default_value = std::int64_t{6000}, .editable = true, .min_value = 500,
			.max_value = 50000,
		},
		{
			.key = "services.line_webhook_targets"sv, .section = SettingSection::Services,
			.label = "LINE webhook サービス"sv,
			.description = "POST /hooks/line/<channel> で受けた LINE webhook を振り分けるサービス。 1 行 1 件の JSON で書く (例 {\"name\":\"mf\",\"url\":\"http://192.0.2.10:8080/integrations/line/webhook\",\"host\":\"mf-hook.example.test\",\"enabled\":true,\"channel\":\"ludiars\",\"keywords\":[\"おてつだい\"]})。 name / channel は英小文字・数字・ハイフン (channel を省くと name と同じ)、 url は http / https、 host は任意で転送時の Host ヘッダ、 keywords は呼びかけの言葉 (任意)、 pushEnabled は Discord のお知らせへの応答を LINE へ push するか (任意、 既定 false)。 保存すると再起動なしで効く。"sv,
			.kind = SettingKind::StringList, .db_key = "services.line_webhook_targets"sv, .editable = true, .validate_items = validate_line_webhook_targets,
		},
		{
			.key = "services.discord_chat_relay_targets"sv, .section = SettingSection::Services,
			.label = "Discord チャット中継 転送先"sv,
			.description = "指定チャンネル (とその中のスレッド) の人間の発言を転送し、 返事を元の発言への返信として投稿する。 1 行 1 件の JSON で書く (例 {\"name\":\"mf\",\"url\":\"http://192.0.2.10:8080/integrations/discord\",\"host\":\"mf-hook.example.test\",\"channelIds\":[\"123456789012345678\"],\"enabled\":true})。 noticeChannelIds (任意) のチャンネルでは bot / webhook のお知らせだけを転送し、 応答の linePush を同じ名前の LINE サービスへ push する。 1 つのチャンネルは 1 つの転送先にだけ書ける。 セッション中継のチャンネルは中継しない。 保存すると再起動なしで効く。"sv,
			.kind = SettingKind::StringList, .db_key = "services.discord_chat_relay_targets"sv, .editable = true, .validate_items = validate_chat_relay_targets,
		},
		{
			.key = "services.lictor_sidecar_port"sv, .section = SettingSection::Services,
			.label = "Lictor セッション接続ポート"sv,
			.description = "LictorがMCP等へ渡す呼出元セッション専用のsidecarポート。固定の既定値は持たず、Cc本体で未設定でも異常ではない。"sv,
			.kind = SettingKind::Integer, .env_name = "LICTOR_PORT"sv,
		},
		{
			.key = "services.meeting_link_enabled"sv, .section = SettingSection::Services,
			.label = "会議の回答者リンク"sv,
			.description = "guild 限定の一回限りの回答者リンクを発行する。 true / false で明示する。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_MEETING_LINK_ENABLED"sv, .default_value = false,
		},
		{
			.key = "services.meeting_link_guild_id"sv, .section = SettingSection::Services,
			.label = "会議リンクの guild"sv,
			.description = "回答者リンクを発行してよい Discord guild ID。 有効時は必須。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_MEETING_LINK_GUILD_ID"sv,
		},
		{
			.key = "services.meeting_link_public_url"sv, .section = SettingSection::Services,
			.label = "会議リンクの公開 URL"sv,
			.description = "回答者リンクに載せる公開 URL。 有効時は必須。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_MEETING_LINK_PUBLIC_URL"sv,
		},
		{
			.key = "services.concordia_base_url"sv, .section = SettingSection::Services,
			.label = "Concordia 自身の URL"sv,
			.description = "MCP サーバ等の別プロセスが叩く Concordia の loopback URL。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_BASE_URL"sv, .default_value = "http://127.0.0.1:11111"sv,
		},
		{
			.key = "services.excubitor_url"sv, .section = SettingSection::Services,
			.label = "Excubitor URL"sv,
			.description = "サービス監視・起動制御を行う Excubitor の base URL。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_EXCUBITOR_URL"sv, .default_value = "http://127.0.0.1:17332"sv,
		},
		{
			.key = "services.excubitor_url_alias"sv, .section = SettingSection::Services,
			.label = "Excubitor URL (慣用キー)"sv,
			.description = "Excubitor 側の慣用 env。 CONCORDIA_EXCUBITOR_URL 未設定のときだけ使う。"sv,
			.kind = SettingKind::String, .env_name = "EXCUBITOR_URL"sv,
		},
		{
			.key = "services.review_build_profiles"sv, .section = SettingSection::Services,
			.label = "OS 別審査ビルド設定"sv,
			.description = "配送を承認した OS、変更パス、登録テストと入力を指定する JSON 配列。未設定時は新規配送を行わない。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_REVIEW_BUILD_PROFILES"sv,
		},
		{
			.key = "services.review_build_exchange"sv, .section = SettingSection::Services,
			.label = "OS 別審査ビルド交換ディレクトリ"sv,
			.description = "Excubitor の EXCUBITOR_REVISOR_BUILD_EXCHANGE と同じ、運用者管理の絶対パス。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_REVIEW_BUILD_EXCHANGE"sv,
		},
		{
			.key = "services.memoria_url"sv, .section = SettingSection::Services,
			.label = "Memoria URL"sv,
			.description = "タスク管理 Memoria の base URL。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_MEMORIA_URL"sv, .default_value = "http://127.0.0.1:5180"sv,
		},
		{
			.key = "services.memoria_base_alias"sv, .section = SettingSection::Services,
			.label = "Memoria URL (コマンド用)"sv,
			.description = "Discord の /mmtask コマンドが参照する Memoria URL。"sv,
			.kind = SettingKind::String, .env_name = "MEMORIA_BASE"sv,
		},
		{
			.key = "services.anatomia_url"sv, .section = SettingSection::Services,
			.label = "Anatomia URL"sv,
			.description = "リポジトリ解析 Anatomia の base URL。"sv,
			.kind = SettingKind::String, .env_name = "ANATOMIA_BASE_URL"sv, .default_value = "http://127.0.0.1:4200"sv,
		},
		{
			.key = "services.anatomia_port"sv, .section = SettingSection::Services,
			.label = "Anatomia ポート"sv,
			.description = "キャッシュ統計とドメインレビューの取得先ポート。 正本は Excubitor catalog。"sv,
			.kind = SettingKind::Integer, .env_name = "ANATOMIA_PORT"sv,
		},
		{
			.key = "services.thaleia_url"sv, .section = SettingSection::Services,
			.label = "Thaleia URL"sv,
			.description = "ドキュメント / 仕様 Thaleia の base URL。"sv,
			.kind = SettingKind::String, .env_name = "THALEIA_BASE_URL"sv, .default_value = "http://127.0.0.1:8890"sv,
		},
		{
			.key = "services.villa_url"sv, .section = SettingSection::Services,
			.label = "Villa URL"sv,
			.description = "PC 台帳 Villa の base URL。 到達不能なら拠点タグ無しで動作する。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_VILLA_URL"sv, .default_value = "http://127.0.0.1:17610"sv,
		},
		{
			.key = "services.edge_path"sv, .section = SettingSection::Services,
			.label = "Edge 実行ファイル"sv,
			.description = "ドメインレビューの層図を画像化する headless Edge の実行ファイル。 未設定なら既知の場所を自動検出する。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_EDGE_PATH"sv,
		},
		{
			.key = "services.mcp_fetch_timeout_ms"sv, .section = SettingSection::Services,
			.label = "MCP fetch タイムアウト (ms)"sv,
			.description = "MCP tool call が backend の hang で無限に待たないための打ち切り時間。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_MCP_FETCH_TIMEOUT_MS"sv, .default_value = std::int64_t{10000},
		},
		{
			.key = "services.vestigium_catalog_path"sv, .section = SettingSection::Services,
			.label = "Vestigium catalog パス"sv,
			.description = "vestigium MCP server が参照する service catalog の場所。"sv,
			.kind = SettingKind::String, .env_name = "VESTIGIUM_CATALOG_PATH"sv,
		},
	};
}

std::vector<SettingDefinition> observability_settings() {
	return {
		{
			.key = "observability.error_autofix"sv, .section = SettingSection::Observability,
			.label = "error 自動修正"sv,
			.description = "検知した error task の自動 fix を有効にする。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_ERROR_AUTOFIX"sv, .default_value = false,
		},
		{
			.key = "observability.error_autofix_cwd"sv, .section = SettingSection::Observability,
			.label = "自動修正の作業ディレクトリ"sv,
			.description = "auto-fix セッションを回す working directory。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_ERROR_AUTOFIX_CWD"sv,
		},
		{
			.key = "observability.error_watch_logs_root"sv, .section = SettingSection::Observability,
			.label = "エラー監視のログルート"sv,
			.description = "Discord エラー監視が tail するログのルート。 未設定なら監視しない。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_ERROR_WATCH_LOGS_ROOT"sv,
		},
		{
			.key = "observability.error_watch_interval_sec"sv, .section = SettingSection::Observability,
			.label = "エラー監視の間隔 (秒)"sv,
			.description = "ログ tail の間隔。 最小 10。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_ERROR_WATCH_INTERVAL_SEC"sv, .default_value = std::int64_t{30},
		},
		{
			.key = "observability.metrics_enabled"sv, .section = SettingSection::Observability,
			.label = "ホストメトリクス採取"sv,
			.description = "CPU / メモリ等のホストメトリクスを採取する。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_METRICS_ENABLED"sv, .default_value = true,
		},
		{
			.key = "observability.metrics_interval_ms"sv, .section = SettingSection::Observability,
			.label = "メトリクス採取間隔 (ms)"sv,
			.description = "ホストメトリクスの採取周期。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_METRICS_INTERVAL_MS"sv, .default_value = std::int64_t{30000},
		},
		{
			.key = "observability.metrics_retention_hours"sv, .section = SettingSection::Observability,
			.label = "メトリクス保持 (時間)"sv,
			.description = "host_metrics を保持する時間。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_METRICS_RETENTION_HOURS"sv, .default_value = std::int64_t{24},
		},
		{
			.key = "observability.aop_metrics"sv, .section = SettingSection::Observability,
			.label = "AOP メトリクス"sv,
			.description = "関数境界の計測を有効にする (診断用)。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_AOP_METRICS"sv, .default_value = false,
		},
		{
			.key = "observability.stall_stack"sv, .section = SettingSection::Observability,
			.label = "停止中のスタック採取"sv,
			.description = "停止中のメインスレッドの実行スタックを採取する。0 で無効。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_STALL_STACK"sv, .default_value = true,
		},
		{
			.key = "observability.stall_stack_ms"sv, .section = SettingSection::Observability,
			.label = "スタック採取の閾値 (ms)"sv,
			.description = "メインスレッドの停止がこの時間続いたときにスタックを採取する。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_STALL_STACK_MS"sv, .default_value = std::int64_t{5000},
		},
		{
			.key = "observability.stall_stack_file"sv, .section = SettingSection::Observability,
			.label = "スタック採取の出力先"sv,
			.description = "停止時のスタックを追記する JSONL。未設定ならログと同じディレクトリの stall-stacks.jsonl。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_STALL_STACK_FILE"sv,
		},
		{
			.key = "observability.aop_metrics_stream"sv, .section = SettingSection::Observability,
			.label = "AOP メトリクスの出力先"sv,
			.description = "AOP 計測の書き出し先ストリーム。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_AOP_METRICS_STREAM"sv,
		},
		{
			.key = "observability.loop_max_consecutive_failures"sv, .section = SettingSection::Observability,
			.label = "周期ループの連続失敗上限"sv,
			.description = "この回数連続で失敗した周期ループを個別停止する。 停止状態は /health に出る。"sv,
			.kind = SettingKind::Integer, .env_name = "CONCORDIA_LOOP_MAX_CONSECUTIVE_FAILURES"sv, .default_value = std::int64_t{5},
		},
		{
			.key = "observability.git_bash_path"sv, .section = SettingSection::Observability,
			.label = "git-bash パス"sv,
			.description = "Windows で claude CLI を spawn する際の git-bash パス。 未設定なら既知の場所を自動検出する。"sv,
			.kind = SettingKind::String, .env_name = "CLAUDE_CODE_GIT_BASH_PATH"sv,
		},
		{
			.key = "observability.watch_report_dependencies"sv, .section = SettingSection::Observability,
			.label = "依存レポート監視"sv,
			.description = "依存関係レポートの監視を有効にする。"sv,
			.kind = SettingKind::Boolean, .env_name = "WATCH_REPORT_DEPENDENCIES"sv, .default_value = false,
		},
	};
}

std::vector<SettingDefinition> logging_settings() {
	return {
		{
			.key = "logging.victorialogs_url"sv, .section = SettingSection::Logging,
			.label = "Cc の VictoriaLogs 接続先"sv,
			.description = "エラー監視で参照するログの URL。Vestigium の共通設定に優先する。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_LOGS_VICTORIALOGS_URL"sv,
		},
		{
			.key = "logging.vestigium_victorialogs_url"sv, .section = SettingSection::Logging,
			.label = "Vestigium の VictoriaLogs 接続先"sv,
			.description = "Cc 専用の接続先が未指定のとき、エラー監視で参照する共通の URL。"sv,
			.kind = SettingKind::String, .env_name = "VESTIGIUM_VICTORIALOGS_URL"sv,
		},
		{
			.key = "logging.level"sv, .section = SettingSection::Logging,
			.label = "ログレベル"sv,
			.description = "出力する最小ログレベル。"sv,
			.kind = SettingKind::Enum, .env_name = "CONCORDIA_LOG_LEVEL"sv, .enum_values = {"debug"sv, "info"sv, "warn"sv, "error"sv},
		},
		{
			.key = "logging.to_file"sv, .section = SettingSection::Logging,
			.label = "ファイル出力"sv,
			.description = "ログをファイルにも書き出す。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_LOG_FILE"sv, .default_value = false,
		},
		{
			.key = "logging.file_path"sv, .section = SettingSection::Logging,
			.label = "ログファイルパス"sv,
			.description = "ファイル出力時の書き出し先。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_LOG_FILE_PATH"sv,
		},
		{
			.key = "logging.vestigium"sv, .section = SettingSection::Logging,
			.label = "Vestigium 連携"sv,
			.description = "共有ロガー Vestigium へ送出する。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_VESTIGIUM"sv, .default_value = false,
		},
		{
			.key = "logging.vestigium_retention_days"sv, .section = SettingSection::Logging,
			.label = "Vestigium 保持 (日)"sv,
			.description = "Vestigium 側の保持期間。"sv,
			.kind = SettingKind::Integer, .env_name = "VESTIGIUM_RETENTION_DAYS"sv,
		},
	};
}

std::vector<SettingDefinition> cache_settings() {
	return {
		{
			.key = "cache.http_enabled"sv, .section = SettingSection::Cache,
			.label = "HTTP キャッシュ"sv,
			.description = "GET 応答の小さな L1 キャッシュ。 TTL はコード上の固定ポリシー。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_HTTP_CACHE_ENABLED"sv, .default_value = true,
		},
		{
			.key = "cache.http_redis_read"sv, .section = SettingSection::Cache,
			.label = "HTTP キャッシュを Redis から読む"sv,
			.description = "L1 キャッシュの読み出しに Redis を使う。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_HTTP_CACHE_REDIS_READ"sv, .default_value = false,
		},
		{
			.key = "cache.redis_enabled"sv, .section = SettingSection::Cache,
			.label = "Redis を使う"sv,
			.description = "共有キャッシュ用 Redis に接続する。 Redis 不在環境では未設定のままにする。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_REDIS_ENABLED"sv, .default_value = false,
		},
		{
			.key = "cache.redis_url"sv, .section = SettingSection::Cache,
			.label = "Redis URL"sv,
			.description = "接続先 Redis。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_REDIS_URL"sv,
		},
		{
			.key = "cache.redis_url_alias"sv, .section = SettingSection::Cache,
			.label = "Redis URL (慣用キー)"sv,
			.description = "CONCORDIA_REDIS_URL 未設定時に使う慣用 env。"sv,
			.kind = SettingKind::String, .env_name = "REDIS_URL"sv,
		},
		{
			.key = "cache.redis_prefix"sv, .section = SettingSection::Cache,
			.label = "Redis キー prefix"sv,
			.description = "他サービスとキーが衝突しないための prefix。"sv,
			.kind = SettingKind::String, .env_name = "CONCORDIA_REDIS_PREFIX"sv,
		},
		{
			.key = "cache.work_repos_redis_read"sv, .section = SettingSection::Cache,
			.label = "repo 一覧を Redis から読む"sv,
			.description = "Work ページの repo 一覧キャッシュを Redis から読む。"sv,
			.kind = SettingKind::Boolean, .env_name = "CONCORDIA_WORK_REPOS_CACHE_REDIS_READ"sv, .default_value = false,
		},
	};
}

} // namespace concordia::settings
