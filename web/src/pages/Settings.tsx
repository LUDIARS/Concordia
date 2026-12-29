import { useState } from "react";
import { SlackSettingsSection } from "./SlackConfig.js";
import { DiscordSettingsSection } from "./DiscordConfig.js";
import { RevisorSettingsSection } from "./RevisorConfig.js";
import { ModelCatalogSection } from "./ModelCatalog.js";
import { NexusSettings } from "./nexus-settings/NexusSettings.js";
import { AutoLoopSection } from "./settings/sections/AutoLoopSection.js";
import {
  AllSettingsSection,
  RuntimeControlsSection,
  ReactionWorkflowSection,
  WorkspaceSection,
  CostBudgetSection,
  LictorSection,
  WebHostsSection,
  CronJobsSection,
  GithubIssueWorkflowSection,
  LineWebhookSecretsSection,
  DiscordChatRelaySecretsSection,
  InterfaceClientsSection,
} from "./settings/sections.js";

// Concordia の「設定」ページ。 設定項目が増えたので左メニュー + セクション構成にした。
// 連携 (Slack/Discord) / モデル / ランタイム制御 / リアクションWF / ワークスペース / Lictor。
// ランタイム kill switch は旧 Rules ページから移設 (Rules はルール CRUD 専用に)。

interface SettingsSection {
  id: string;
  label: string;
  hint: string;
  /**
   * スカラー項目の編集は「すべて」へ寄せたので、 外したセクションから
   * そこへ戻る導線が要る。 タブの選択はこの画面のローカル state なので、
   * 遷移手段はセクション側へ渡す。
   */
  render: (openAllSettings: () => void) => React.ReactNode;
}

const SECTIONS: SettingsSection[] = [
  {
    // W5: DB / env にしかない設定も含めた全項目。 個別セクションは編集の作法が
    // 特殊なもの (トークン検証・cron の対応表等) を引き続き担当する。
    id: "all",
    label: "すべて",
    hint: "DB / env の全設定を出所付きで一覧 (env 専用は表示のみ)",
    render: () => <section className="border border-border rounded p-4"><AllSettingsSection /></section>,
  },
  {
    id: "integrations",
    label: "連携",
    hint: "Slack / Discord / Revisor (DB+暗号化)",
    render: () => (
      <div className="space-y-6">
        <section className="border border-border rounded p-4"><SlackSettingsSection /></section>
        <section className="border border-border rounded p-4"><DiscordSettingsSection /></section>
        <section className="border border-border rounded p-4"><RevisorSettingsSection /></section>
      </div>
    ),
  },
  {
    id: "models",
    label: "モデル",
    hint: "delegation / report で使うモデルカタログ",
    render: () => <section className="border border-border rounded p-4"><ModelCatalogSection /></section>,
  },
  {
    id: "runtime",
    label: "ランタイム制御",
    hint: "chat-mute / rules-enabled / Discord bot",
    render: () => <section className="border border-border rounded p-4"><RuntimeControlsSection /></section>,
  },
  {
    id: "auto-loop",
    label: "オートループ",
    hint: "プロジェクト別の Actio 自動処理",
    render: () => <section className="border border-border rounded p-4"><AutoLoopSection /></section>,
  },
  {
    id: "nexus-settings",
    label: "Nexus の設定",
    hint: "各自の Nexus の設定のうち、持ち主が認めるまで効かない変更と、認めた分の取り消し",
    render: () => (
      <section className="space-y-3 rounded border border-border p-4">
        <h2 className="text-base font-semibold">Nexus の設定</h2>
        <NexusSettings />
      </section>
    ),
  },
  {
    id: "reaction",
    label: "リアクションWF",
    hint: "ON/OFF + 絵文字→アクション マッピング",
    render: (openAllSettings) => <section className="border border-border rounded p-4"><ReactionWorkflowSection onOpenAllSettings={openAllSettings} /></section>,
  },
  {
    id: "workspace",
    label: "ワークスペース",
    hint: "ワークスペースルート / GitHub Organization",
    render: () => <section className="border border-border rounded p-4"><WorkspaceSection /></section>,
  },
  {
    id: "cost",
    label: "コスト予算",
    hint: "日次トークン上限 + 超過で命令ブロック",
    render: (openAllSettings) => <section className="border border-border rounded p-4"><CostBudgetSection onOpenAllSettings={openAllSettings} /></section>,
  },
  {
    id: "lictor",
    label: "Lictor",
    hint: "spawn の Lictor 起動 (auto / dev / prod)",
    render: (openAllSettings) => <section className="border border-border rounded p-4"><LictorSection onOpenAllSettings={openAllSettings} /></section>,
  },
  {
    id: "cron-jobs",
    label: "定期実行",
    hint: "週次レビュー等、内部 cron が呼ぶテンプレの切り替え",
    render: () => <section className="border border-border rounded p-4"><CronJobsSection /></section>,
  },
  {
    id: "github-issue-workflow",
    label: "GitHub Issue",
    hint: "Cc ラベルの Issue を修正 → 審査 → GitHub PR まで回す",
    render: (openAllSettings) => (
      <section className="border border-border rounded p-4">
        <GithubIssueWorkflowSection onOpenAllSettings={openAllSettings} />
      </section>
    ),
  },
  {
    id: "line-webhook",
    label: "LINE / Discord 中継",
    hint: "LINE の共用チャネルの秘密値・サービスの中継トークンと呼びかけの言葉・トークごとの紐付けと、 Discord の中継トークン",
    render: () => (
      <div className="space-y-3">
        <section className="border border-border rounded p-4"><LineWebhookSecretsSection /></section>
        <section className="border border-border rounded p-4"><DiscordChatRelaySecretsSection /></section>
      </div>
    ),
  },
  {
    id: "interface-clients",
    label: "クライアントの鍵",
    hint: "CLI と MCP (AI) が使う鍵の発行と失効",
    render: () => <section className="border border-border rounded p-4"><InterfaceClientsSection /></section>,
  },
  {
    id: "web-hosts",
    label: "Web ホスト",
    hint: "Vite allowedHosts (Tunnel / Tailscale 等の外部ホスト名)",
    render: () => <section className="border border-border rounded p-4"><WebHostsSection /></section>,
  },
];

/** @implements spec/tasks/2026-08-09-settings-duplicate-display-cleanup.md */
export function Settings() {
  const [active, setActive] = useState<string>(SECTIONS[0].id);
  const current = SECTIONS.find((s) => s.id === active) ?? SECTIONS[0];

  /** @implements spec/tasks/2026-08-09-settings-duplicate-display-cleanup.md */
  function openAllSettings(): void {
    setActive("all");
  }

  return (
    <div className="space-y-4">
      <header>
        <h1 className="text-xl font-semibold">設定</h1>
        <p className="text-subtle text-sm mt-1">
          サービス内で変更できる設定. 多くは保存時に即時反映 (一部はワークスペースルート等 bot 再起動で反映).
        </p>
      </header>

      <div className="grid grid-cols-1 md:grid-cols-[200px_1fr] gap-4">
        <nav className="space-y-1">
          {SECTIONS.map((s) => (
            <button
              key={s.id}
              onClick={() => setActive(s.id)}
              className={
                "w-full text-left px-3 py-2 rounded border text-sm " +
                (s.id === active
                  ? "bg-accent/15 border-accent text-accent"
                  : "bg-surface border-border text-text hover:border-accent/50")
              }
            >
              <div className="font-medium">{s.label}</div>
              <div className="text-[11px] text-subtle mt-0.5 leading-tight">{s.hint}</div>
            </button>
          ))}
        </nav>

        <div className="min-w-0">{current.render(openAllSettings)}</div>
      </div>
    </div>
  );
}
