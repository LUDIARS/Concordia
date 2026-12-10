/**
 * Delegation templates + runs repository.
 *
 * spec/delegation.md §2 が schema の正本.
 *
 * DB は非同期の口越しに触る (spec/design/db-port.md)。 いくつかの文に分かれる読み書きは 1 つのトランザクションで行う。
 */

import { dialectOf } from "./port/dialect.js";
import { randomUUID } from "node:crypto";
import { applyDelegationProviderPolicy } from "../delegation/provider-policy.js";
import { endDiscordSessionChannelsOn } from "./discord-session-channel-end.js";
import { queryOne } from "./port/db-port.js";
import type { DbPort, DbQueryable } from "./port/types.js";
import { canonicalTemplateCallName } from "../delegation/template-call-names.js";

// 論理 provider プリセット。 claude/codex/gemini は同名 CLI に 1:1。
// gemma4-12 は「ローカル LLM 委託レーン」で、 実体は codex CLI を OSS (Ollama) 経由で
// 起動するが、 推論は OpenAI ではなくローカルモデル (既定 Gemma 4 12B)。 旧名は gamma
// (DB に永続化済みの値は resolveDelegationSpawn が後方互換で受理する)。
// codex-sdk は Satelles のヘッドレスレーン (spec/feature/delegation.md §13.2)。 Lictor /
// wt.exe を経由せず `satelles run|serve` を直接起動する。 effort 系は codex ファミリ扱い
// (src/control/provider-preset.ts:isCodexFamilyProvider)。
// 解決は src/control/provider-preset.ts:resolveDelegationSpawn が単一情報源。
export type DelegationProvider = "claude" | "codex" | "codex-sdk" | "gemini" | "agy" | "grok" | "gemma4-12";
export const DELEGATION_PROVIDERS: readonly DelegationProvider[] = ["claude", "codex", "codex-sdk", "gemini", "agy", "grok", "gemma4-12"];

// Delegation の雇用形態カテゴリ (spec/feature/delegation.md §2)。
//   employee   = 従業員: セッションワーカー。spawn で対話セッションとして起動する汎用実装レーン
//   freelancer = フリーランサー: caller (delegation_invoke / call_only) で呼び出す特化型指示タスク
//   parttimer  = パートタイマー: スケジューラ (cron / morning) が時限起動するタスク
// zod / UI / portable はこの定数を単一情報源として参照する (DELEGATION_PROVIDERS と同パターン)。
export type DelegationCategory = "employee" | "freelancer" | "parttimer" | "test-qa";
export const DELEGATION_CATEGORIES: readonly DelegationCategory[] = ["employee", "freelancer", "parttimer", "test-qa"];
export const DELEGATION_CATEGORY_LABELS: Readonly<Record<DelegationCategory, string>> = {
  employee: "従業員",
  freelancer: "フリーランサー",
  parttimer: "パートタイマー",
  "test-qa": "テスト・QA",
};
export const DEFAULT_DELEGATION_CATEGORY: DelegationCategory = "employee";

export interface DelegationTemplateRow {
  id: string;
  call_name: string;
  title: string;
  description: string;
  target_provider: DelegationProvider;
  /** spawn する CLI に `--model` で渡す値。 null = provider CLI の config 既定に委ねる */
  model: string | null;
  runtime_options_json: string;
  prompt_template: string;
  input_schema: string;          // JSON string
  default_cwd: string | null;
  /** 対象プロジェクト名 (cwd と別に delegation が持つ。 famulus auto-model のヒント等)。 */
  project: string | null;
  is_active: number;
  /** チャット表示用絵文字。 空文字 = モデル/provider フォールバック */
  emoji: string;
  /** 1 = LLM 委託専用テンプレ。 Discord/Slack の spawn ドロップダウンに出さない */
  call_only: number;
  /** 1 = Session forum の spawn-by-post 用タグとして公開する */
  forum_tag: number;
  /**
   * 1 = コードを書かないテンプレ (レビュー / 調査 / 報告)。 成果物が feature branch では
   * ないため、 完了証跡ガード (delegation/completion-evidence.ts) の対象外にする。
   */
  review_only: number;
  /** 雇用形態カテゴリ (employee | freelancer | parttimer)。 既定 employee */
  category: DelegationCategory;
  supervisor_platform?: string | null;
  supervisor_user_id?: string | null;
  sort_order: number;
  created_at: number;
  updated_at: number;
}

export type DelegationTemplateOverrideScopeKind = "platform" | "site";
export interface DelegationCategoryDefaultRow {
  scope_kind: "site";
  scope_key: string;
  category: string;
  is_active: number;
  updated_at: number;
}

export interface DelegationTemplateOverrideRow {
  id: string;
  template_id: string;
  scope_kind: DelegationTemplateOverrideScopeKind;
  scope_key: string;
  patch_json: string;
  is_active: number;
  created_at: number;
  updated_at: number;
}

export interface UpsertTemplateOverrideInput {
  template_id: string;
  scope_kind: DelegationTemplateOverrideScopeKind;
  scope_key: string;
  patch_json: string;
  is_active?: boolean;
}

/** delegation run のライフサイクル状態。 一覧 API の ?status= もこの語彙で検証する。 */
export const DELEGATION_RUN_STATUSES = [
  "queued",
  "launching",
  "pending",
  "spawned",
  "spawn_failed",
  "running",
  "blocked",
  "completed",
  "failed",
] as const;

export type DelegationRunStatus = (typeof DELEGATION_RUN_STATUSES)[number];

export interface DelegationRunRow {
  id: string;
  template_id: string | null;
  /** 起動時の category snapshot。 null は旧 run / category 不明で、証跡を要求する側に倒す。 */
  category: DelegationCategory | null;
  call_name: string;
  target_provider: DelegationProvider;
  parent_session_id: string | null;
  child_session_id: string | null;
  args_json: string;
  rendered_prompt: string;
  prompt_file_path: string;
  spawn_pid: number | null;
  spawn_command: string | null;   // JSON array
  triggered_by: string | null;
  /**
   * queued = 同時実行上限に達していたため spawn を保留した状態 (queue_payload_json に
   * 起動入力一式を持ち、 スロットが空き次第 FIFO で spawn される)。
   */
  status: DelegationRunStatus;
  error: string | null;
  /** queued の間だけ入る起動入力 (JSON)。 spawn 後は null に落とす。 */
  queue_payload_json: string | null;
  queue_owner?: string | null;
  queue_lease_until?: number | null;
  queue_fencing_token?: number;
  effort_level?: string | null;
  effort_source?: string | null;
  effort_bucket?: string | null;
  effective_model?: string | null;
  fast_mode?: number;
  spawn_cwd?: string | null;
  spawn_branch?: string | null;
  spawn_worktree_path?: string | null;
  spawn_worktree_created?: number;
  /** worktree 解決の結果状態 (created / reused / none-by-design / none-shared-checkout)。 */
  spawn_worktree_state?: string | null;
  /** prompt へ本文同梱した別リポ md の一覧 (JSON 配列。 `<project>:<repo-relative-path>`)。 */
  bundled_docs?: string | null;
  effort_decision_id?: number | null;
  finished_at?: number | null;
  team_id?: string | null;
  /** 起動した部署 (spec/feature/departments.md)。 null = 未配属。 */
  department_id?: string | null;
  /** 子会社起点の run 所有者。 null = 本社。 */
  subsidiary_id?: string | null;
  supervisor_platform?: string | null;
  supervisor_user_id?: string | null;
  /** watchdog が最後にこの run を点検した時刻 (epoch-ms)。 */
  watchdog_last_check_at?: number | null;
  /** watchdog が子へ確認 inject を送った回数。 */
  watchdog_nudge_count?: number;
  /** 直近の確認 inject の時刻 (epoch-ms)。 cooldown の根拠。 */
  watchdog_last_nudge_at?: number | null;
  /** 親へのエスカレーション通知を送った時刻 (epoch-ms)。 null = 未送 (1 回きりの保証)。 */
  watchdog_escalated_at?: number | null;
  /** 1 = 段階注入 (初回=調査ブリーフ / 後追い=実装タスク) で起動した run。 */
  staged_injection?: number;
  /** 実装タスク (第2段階) を配信した時刻 (epoch-ms)。 null = 未配信 (1 回きりの保証)。 */
  staged_followup_at?: number | null;
  /** 委託先から届いた調査報告 (証跡)。 */
  investigation_summary?: string | null;
  /** 関連付けた Memoria タスク id。 null = 未作成。 */
  memoria_task_id?: string | null;
  memoria_task_url?: string | null;
  created_at: number;
}

/** spawn 中/実行中とみなす status (= 同時実行スロットを 1 つ占有する)。 */
export const DELEGATION_ACTIVE_STATUSES: readonly DelegationRunRow["status"][] = ["launching", "spawned", "running"];
export const PARTIAL_REQUEUE_CLAIM_ERROR = "partial_requeue_in_progress";
export const REVIEW_ONLY_UNFINISHED_RUN_ERROR = "review_only_locked_by_unfinished_runs";

export interface InputSchemaItem {
  name: string;
  type: "string" | "number" | "boolean";
  required: boolean;
  description?: string;
  default?: string | number | boolean;
}

export interface CreateTemplateInput {
  call_name: string;
  title: string;
  description?: string;
  target_provider: DelegationProvider;
  model?: string | null;
  runtime_options?: Record<string, unknown>;
  prompt_template: string;
  input_schema?: InputSchemaItem[];
  default_cwd?: string | null;
  project?: string | null;
  is_active?: boolean;
  emoji?: string;
  call_only?: boolean;
  forum_tag?: boolean;
  review_only?: boolean;
  category?: DelegationCategory;
  sort_order?: number;
}

export interface UpdateTemplateInput {
  title?: string;
  description?: string;
  target_provider?: DelegationProvider;
  model?: string | null;
  runtime_options?: Record<string, unknown>;
  prompt_template?: string;
  input_schema?: InputSchemaItem[];
  default_cwd?: string | null;
  project?: string | null;
  is_active?: boolean;
  emoji?: string;
  call_only?: boolean;
  forum_tag?: boolean;
  review_only?: boolean;
  category?: DelegationCategory;
  sort_order?: number;
}

export interface CreateRunInput {
  /** 事前確保された run id。 省略時は repo が UUID を生成する */
  id?: string;
  template_id: string | null;
  /** テンプレートを後から編集・削除しても完了判定が変わらないよう起動時に固定する。 */
  category?: DelegationCategory | null;
  call_name: string;
  target_provider: DelegationProvider;
  parent_session_id?: string | null;
  child_session_id?: string | null;
  args: Record<string, unknown>;
  rendered_prompt: string;
  prompt_file_path: string;
  spawn_pid: number | null;
  spawn_command: string[] | null;
  triggered_by: string | null;
  status: DelegationRunRow["status"];
  error?: string | null;
  /** status='queued' で作るときの起動入力 (JSON)。 */
  queue_payload_json?: string | null;
  effort_level?: string | null;
  effort_source?: string | null;
  effort_bucket?: string | null;
  effective_model?: string | null;
  fast_mode?: boolean;
  spawn_cwd?: string | null;
  spawn_branch?: string | null;
  spawn_worktree_path?: string | null;
  spawn_worktree_created?: boolean;
  spawn_worktree_state?: string | null;
  effort_decision_id?: number | null;
  finished_at?: number | null;
  team_id?: string | null;
  /** 起動した部署。 null = 未配属。 */
  department_id?: string | null;
  /** 子会社起点の run 所有者。 null = 本社。 */
  subsidiary_id?: string | null;
  /** 旧: 段階注入で起動したか。 段階注入は 2026-08-21 に廃止 (新規 run は常に false)。 */
  staged_injection?: boolean;
  /** run id を spawn 前に確保する経路で固定した作成時刻。省略時は現在時刻。 */
  created_at?: number;
}

/** spawn 試行後に run へ焼き戻す結果 (キュー払い出し時も同じ形)。 */
export interface RunSpawnOutcome {
  target_provider?: DelegationProvider;
  status: DelegationRunRow["status"];
  spawn_pid: number | null;
  spawn_command: string[] | null;
  error?: string | null;
  effort_level?: string | null;
  effort_source?: string | null;
  effort_bucket?: string | null;
  effective_model?: string | null;
  fast_mode?: boolean;
  spawn_cwd?: string | null;
  spawn_branch?: string | null;
  spawn_worktree_path?: string | null;
  spawn_worktree_created?: boolean;
  spawn_worktree_state?: string | null;
  effort_decision_id?: number | null;
  /** queued → spawn の払い出し経路でも段階注入の別を焼き戻す。 */
  staged_injection?: boolean;
}

export class DelegationRepo {
  constructor(private readonly db: DbPort) {}

  // ── templates ─────────────────────────────────────────────

  /** seed の定義で作るか更新する。 持ち主が編集した prompt は残す。 1 つのトランザクションで行う。 */
  async upsertTemplate(input: CreateTemplateInput): Promise<DelegationTemplateRow> {
    return this.db.transaction(async (tx) => {
      const existing = await findTemplateByCallName(tx, input.call_name);
      if (existing) {
        const hasEditedPrompt = Boolean(await queryOne(
          tx,
          "SELECT template_id FROM delegation_template_prompt_edits WHERE template_id = ?",
          [existing.id],
        ));
        const seeded = await updateTemplate(tx, existing.id, {
          title: input.title,
          description: input.description,
          target_provider: input.target_provider,
          model: input.model,
          runtime_options: input.runtime_options,
          prompt_template: hasEditedPrompt ? existing.prompt_template : input.prompt_template,
          input_schema: input.input_schema,
          default_cwd: input.default_cwd,
          project: input.project,
          is_active: input.is_active,
          emoji: input.emoji,
          call_only: input.call_only,
          forum_tag: input.forum_tag,
          review_only: input.review_only,
          category: input.category,
          sort_order: input.sort_order,
        }, {}) ?? existing;
        if (!hasEditedPrompt) {
          await tx.exec("DELETE FROM delegation_template_prompt_edits WHERE template_id = ?", [existing.id]);
        }
        return seeded;
      }
      return createTemplate(tx, input);
    });
  }

  async createTemplate(input: CreateTemplateInput): Promise<DelegationTemplateRow> {
    return this.db.transaction((tx) => createTemplate(tx, input));
  }

  async updateTemplate(id: string, patch: UpdateTemplateInput, options: { markPromptEdited?: boolean } = {}): Promise<DelegationTemplateRow | null> {
    return this.db.transaction((tx) => updateTemplate(tx, id, patch, options));
  }

  async deactivateTemplate(id: string): Promise<boolean> {
    const r = await this.db.exec(
      `UPDATE delegation_templates SET is_active = 0, updated_at = ? WHERE id = ?`,
      [Date.now(), id],
    );
    return r.changes > 0;
  }

  /**
   * テンプレート定義だけを物理削除し、実行履歴は denormalized call_name と provider で残す。
   * delegation_runs.template_id には FK が無い既存 DB もあるため、先に明示的に NULL 化する。
   */
  async deleteTemplatePermanently(id: string): Promise<boolean> {
    return this.db.transaction(async (tx) => {
      await tx.exec(`UPDATE delegation_runs SET template_id = NULL WHERE template_id = ?`, [id]);
      await tx.exec(`DELETE FROM delegation_template_overrides WHERE template_id = ?`, [id]);
      return (await tx.exec(`DELETE FROM delegation_templates WHERE id = ?`, [id])).changes > 0;
    });
  }

  async findTemplate(id: string): Promise<DelegationTemplateRow | null> {
    return findTemplate(this.db, id);
  }

  async findTemplateByCallName(call_name: string): Promise<DelegationTemplateRow | null> {
    return findTemplateByCallName(this.db, call_name);
  }

  /** Rename in place: prompt edit provenance, model pins and run identities remain attached. */
  async renameTemplateCallName(previous: string, next: string): Promise<void> {
    await this.db.transaction(async (tx) => {
      const row = await queryOne<{ id: string }>(tx, "SELECT id FROM delegation_templates WHERE call_name = ?", [previous]);
      if (!row) return;
      if (await queryOne(tx, "SELECT id FROM delegation_templates WHERE call_name = ?", [next])) {
        throw new Error(`delegation_template_name_collision:${previous}:${next}`);
      }
      await tx.exec("UPDATE delegation_templates SET call_name = ?, updated_at = ? WHERE id = ?", [next, Date.now(), row.id]);
    });
  }

  async isTemplatePromptEdited(templateId: string): Promise<boolean> {
    return Boolean(await queryOne(this.db, "SELECT 1 FROM delegation_template_prompt_edits WHERE template_id = ?", [templateId]));
  }

  /** Preserve an existing prompt whose provenance cannot be proven to match the current seed. */
  async markTemplatePromptEdited(templateId: string): Promise<void> {
    await this.db.exec(`INSERT INTO delegation_template_prompt_edits(template_id, updated_at)
      VALUES (?, ?) ON CONFLICT(template_id) DO NOTHING`, [templateId, Date.now()]);
  }

  async listTemplates(options: { includeInactive?: boolean } = {}): Promise<DelegationTemplateRow[]> {
    const sql = options.includeInactive
      ? `SELECT * FROM delegation_templates ORDER BY sort_order ASC, call_name ASC`
      : `SELECT * FROM delegation_templates WHERE is_active = 1 ORDER BY sort_order ASC, call_name ASC`;
    return this.db.query<DelegationTemplateRow>(sql);
  }

  /** Catalog labels without loading prompt bodies into a list response. */
  async listTemplateSummaries(): Promise<Array<{ id: string; title: string; input_schema: string }>> {
    return this.db.query<{ id: string; title: string; input_schema: string }>(
      "SELECT id, title, input_schema FROM delegation_templates ORDER BY sort_order ASC, call_name ASC",
    );
  }

  async listTemplateOverrides(templateId?: string): Promise<DelegationTemplateOverrideRow[]> {
    return templateId
      ? this.db.query<DelegationTemplateOverrideRow>(
        "SELECT * FROM delegation_template_overrides WHERE template_id = ? ORDER BY scope_kind, scope_key",
        [templateId],
      )
      : this.db.query<DelegationTemplateOverrideRow>(
        "SELECT * FROM delegation_template_overrides ORDER BY template_id, scope_kind, scope_key",
      );
  }

  async upsertTemplateOverride(input: UpsertTemplateOverrideInput): Promise<DelegationTemplateOverrideRow> {
    validateTemplateOverrideScope(input.scope_kind, input.scope_key);
    return this.db.transaction(async (tx) => {
      if (!await findTemplate(tx, input.template_id)) throw new Error("template_not_found");
      const now = Date.now();
      const current = await queryOne<{ id: string }>(
        tx,
        "SELECT id FROM delegation_template_overrides WHERE template_id = ? AND scope_kind = ? AND scope_key = ?",
        [input.template_id, input.scope_kind, input.scope_key],
      );
      const id = current?.id ?? randomUUID();
      if (current) {
        await tx.exec(
          "UPDATE delegation_template_overrides SET patch_json = ?, is_active = COALESCE(?, is_active), updated_at = ? WHERE id = ?",
          [input.patch_json, input.is_active === undefined ? null : input.is_active ? 1 : 0, now, current.id],
        );
      } else {
        await tx.exec(`INSERT INTO delegation_template_overrides (id, template_id, scope_kind, scope_key, patch_json, is_active, created_at, updated_at)
          VALUES (?, ?, ?, ?, ?, ?, ?, ?)`,
        [id, input.template_id, input.scope_kind, input.scope_key, input.patch_json, input.is_active === false ? 0 : 1, now, now]);
      }
      return (await queryOne<DelegationTemplateOverrideRow>(tx, "SELECT * FROM delegation_template_overrides WHERE id = ?", [id]))!;
    });
  }

  async deleteTemplateOverride(id: string): Promise<boolean> {
    return (await this.db.exec("DELETE FROM delegation_template_overrides WHERE id = ?", [id])).changes > 0;
  }

  /** 拠点ごとの category 既定値 (spec/feature/delegation.md §2.3)。 */
  async listCategoryDefaults(): Promise<DelegationCategoryDefaultRow[]> {
    return this.db.query<DelegationCategoryDefaultRow>(
      "SELECT * FROM delegation_category_defaults ORDER BY scope_kind, scope_key, category",
    );
  }

  async upsertCategoryDefault(input: { scope_key: string; category: DelegationCategory; is_active: boolean }): Promise<DelegationCategoryDefaultRow> {
    validateTemplateOverrideScope("site", input.scope_key);
    if (!(DELEGATION_CATEGORIES as readonly string[]).includes(input.category)) throw new Error("invalid_category");
    return this.db.transaction(async (tx) => {
      await tx.exec(`INSERT INTO delegation_category_defaults (scope_kind, scope_key, category, is_active, updated_at)
        VALUES ('site', ?, ?, ?, ?)
        ON CONFLICT(scope_kind, scope_key, category) DO UPDATE SET is_active = excluded.is_active, updated_at = excluded.updated_at`,
      [input.scope_key, input.category, input.is_active ? 1 : 0, Date.now()]);
      return (await queryOne<DelegationCategoryDefaultRow>(
        tx,
        "SELECT * FROM delegation_category_defaults WHERE scope_kind = 'site' AND scope_key = ? AND category = ?",
        [input.scope_key, input.category],
      ))!;
    });
  }

  async deleteCategoryDefault(scopeKey: string, category: string): Promise<boolean> {
    return (await this.db.exec(
      "DELETE FROM delegation_category_defaults WHERE scope_kind = 'site' AND scope_key = ? AND category = ?",
      [scopeKey, category],
    )).changes > 0;
  }

  // ── runs ──────────────────────────────────────────────────
  /** tx を渡すと呼ぶ側の書き込みのトランザクションの中で書く。 */
  async followRoleModels(before: { provider: string; role: string; modelId: string }, next: { modelId: string }, tx: DbQueryable = this.db): Promise<void> {
    if (before.provider !== "codex" || before.role !== "sol") return;
    await tx.exec(
      "UPDATE delegation_templates SET model=? WHERE id IN (SELECT template_id FROM delegation_model_following WHERE role='sol') AND target_provider='codex' AND model=?",
      [next.modelId, before.modelId],
    );
  }
  async isModelFollowing(templateId: string): Promise<boolean> {
    return Boolean(await queryOne(this.db, "SELECT template_id FROM delegation_model_following WHERE template_id=?", [templateId]));
  }
  async pinTemplateModel(templateId: string): Promise<void> {
    await this.db.exec("DELETE FROM delegation_model_following WHERE template_id=?", [templateId]);
  }
  async trackTemplateModel(templateId: string): Promise<void> {
    await this.db.exec("INSERT INTO delegation_model_following(template_id,role) VALUES(?,'sol') ON CONFLICT DO NOTHING", [templateId]);
  }

  async createRun(input: CreateRunInput): Promise<DelegationRunRow> {
    const id = input.id ?? randomUUID();
    const now = input.created_at ?? Date.now();
    return this.db.transaction(async (tx) => {
      await tx.exec(`
        INSERT INTO delegation_runs(
          id, template_id, category, call_name, target_provider, parent_session_id, child_session_id, args_json,
          rendered_prompt, prompt_file_path, spawn_pid, spawn_command,
          triggered_by, status, error, queue_payload_json, effort_level, effort_source,
          effort_bucket, effective_model, fast_mode, spawn_cwd, spawn_branch,
          spawn_worktree_path, spawn_worktree_created, spawn_worktree_state, effort_decision_id, finished_at,
          team_id, subsidiary_id, staged_injection, created_at, department_id
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
      `, [
        id,
        input.template_id,
        input.category ?? null,
        input.call_name,
        applyDelegationProviderPolicy(input.target_provider),
        input.parent_session_id ?? null,
        input.child_session_id ?? null,
        JSON.stringify(input.args ?? {}),
        input.rendered_prompt,
        input.prompt_file_path,
        input.spawn_pid,
        input.spawn_command ? JSON.stringify(input.spawn_command) : null,
        input.triggered_by,
        input.status,
        input.error ?? null,
        input.queue_payload_json ?? null,
        input.effort_level ?? null,
        input.effort_source ?? null,
        input.effort_bucket ?? null,
        input.effective_model ?? null,
        input.fast_mode ? 1 : 0,
        input.spawn_cwd ?? null,
        input.spawn_branch ?? null,
        input.spawn_worktree_path ?? null,
        input.spawn_worktree_created ? 1 : 0,
        input.spawn_worktree_state ?? null,
        input.effort_decision_id ?? null,
        input.finished_at ?? (isTerminalStatus(input.status) ? now : null),
        input.team_id ?? null,
        input.subsidiary_id ?? null,
        input.staged_injection ? 1 : 0,
        now,
        input.department_id ?? null,
      ]);
      return (await findRun(tx, id))!;
    });
  }

  // ── 実行キュー ────────────────────────────────────────────

  /**
   * 待機中 (queued) の run を投入順 (FIFO) に返す。 created_at は ms なので同一 ms に
   * 複数投入されうる (キューが効くのは高負荷時 = まさに同時投入時) 。 その並びが UUID 順に
   * なって追い越しが起きないよう、 同時刻は挿入順 (rowid) で解く。
   */
  async listQueuedRuns(limit = 200): Promise<DelegationRunRow[]> {
    return this.db.query<DelegationRunRow>(
      `SELECT * FROM delegation_runs WHERE status = 'queued' ORDER BY created_at ASC, rowid ASC LIMIT ?`,
      [limit],
    );
  }

  /**
   * 子セッション id から最新の run を引く。 委託子セッションの Question を親 (委託元)
   * へリレーするときの親解決に使う (同じ子セッションが複数 run を持つのは再利用時のみで、
   * 現行 run = 最新作成が正)。
   */
  async findRunByChildSession(childSessionId: string): Promise<DelegationRunRow | null> {
    return queryOne<DelegationRunRow>(
      this.db,
      `SELECT * FROM delegation_runs WHERE child_session_id = ? ORDER BY created_at DESC, rowid DESC LIMIT 1`,
      [childSessionId],
    );
  }

  /** spawn 済み / 実行中の run (= 同時実行スロットの候補)。 stale 判定は呼び出し側 (queue.ts)。 */
  async listActiveRuns(): Promise<DelegationRunRow[]> {
    return this.db.query<DelegationRunRow>(
      `SELECT * FROM delegation_runs WHERE status IN ('launching', 'spawned', 'running') ORDER BY created_at ASC`,
    );
  }

  /**
   * 終了扱いになった run のうち子 session を持つもの (新しい順)。
   * finished-run-reaper がプロセス残留 (ゾンビ) を判定するための入力。
   */
  async listFinishedRunsWithChildSession(limit = 200): Promise<DelegationRunRow[]> {
    return this.db.query<DelegationRunRow>(
      `SELECT * FROM delegation_runs
       WHERE status IN ('completed', 'failed')
         AND finished_at IS NOT NULL
         AND child_session_id IS NOT NULL
       ORDER BY finished_at DESC
       LIMIT ?`,
      [limit],
    );
  }

  /** Queue capacity also remains occupied while a partial replacement is being launched. */
  /** `db` を渡すと、 その接続 (claim のトランザクション) の上で読む。 */
  async listSlotOccupyingRuns(db: DbQueryable = this.db): Promise<DelegationRunRow[]> {
    return db.query<DelegationRunRow>(
      `SELECT * FROM delegation_runs
       WHERE status IN ('launching', 'spawned', 'running')
          OR (status = 'blocked' AND error = ?)
       ORDER BY created_at ASC`,
      [PARTIAL_REQUEUE_CLAIM_ERROR],
    );
  }

  // ── run watchdog の永続状態 (spec/tasks/2026-08-08-delegation-run-watchdog.md) ──

  /** watchdog がこの run を点検した事実だけを記録する (nudge の有無は問わない)。 */
  async recordWatchdogCheck(id: string, nowMs: number): Promise<void> {
    await this.db.exec(`UPDATE delegation_runs SET watchdog_last_check_at = ? WHERE id = ?`, [nowMs, id]);
  }

  /** 子への確認 inject を記録する。 回数と時刻が cooldown / エスカレーション判断の根拠。 */
  async recordWatchdogNudge(id: string, nowMs: number, lastActivityMs: number): Promise<void> {
    await this.db.exec(
      `UPDATE delegation_runs
       SET watchdog_nudge_count = CASE
             WHEN watchdog_last_nudge_at IS NULL OR watchdog_last_nudge_at >= ? THEN watchdog_nudge_count + 1
             ELSE 1
           END,
           watchdog_last_nudge_at = ?, watchdog_last_check_at = ?
       WHERE id = ?`,
      [lastActivityMs, nowMs, nowMs, id],
    );
  }

  /**
   * 親へのエスカレーション通知を記録する。 未送 (null) のときだけ書き込み、 書けたかを
   * 返す — 同一 run への二重通知を DB 側で防ぐ (プロセス再起動をまたいでも 1 回きり)。
   */
  async recordWatchdogEscalation(id: string, nowMs: number): Promise<boolean> {
    const result = await this.db.exec(
      `UPDATE delegation_runs SET watchdog_escalated_at = ?, watchdog_last_check_at = ?
       WHERE id = ? AND watchdog_escalated_at IS NULL`,
      [nowMs, nowMs, id],
    );
    return result.changes > 0;
  }

  // ── 委託 run の追跡タスク / 旧段階注入の残置列 ──
  // 段階注入は 2026-08-21 に廃止 (spec/feature/delegation-implementation-inject.md §1)。
  // `investigation_summary` / `staged_followup_at` / `staged_injection` の各列は既存行の
  // 読み出し (Discord の旧 run 表示など) のためだけに残す。 書き手はもう無いので、
  // 対応する writer (recordInvestigationReport / markStagedFollowupDelivered) は削除した。
  // memoria_task_id だけは現行の起票経路が引き続き使う。

  /**
   * 委託 prompt へ本文同梱した別リポ md を記録する (`<project>:<repo-relative-path>`)。
   * 何を渡したのかを run から追えるようにするための観測点で、 起動判定には使わない。
   */
  async recordBundledDocs(id: string, labels: readonly string[]): Promise<boolean> {
    const result = await this.db.exec(`UPDATE delegation_runs SET bundled_docs = ? WHERE id = ?`, [JSON.stringify(labels), id]);
    return result.changes > 0;
  }

  /**
   * Memoria タスクを run に関連付ける。 未関連 (NULL) のときだけ書き、 書けたかを返す —
   * 同じ run への二重起票を DB 側で防ぐ (プロセス再起動をまたいでも 1 回きり)。
   */
  async recordMemoriaTask(id: string, taskId: string, taskUrl: string): Promise<boolean> {
    const result = await this.db.exec(
      `UPDATE delegation_runs SET memoria_task_id = ?, memoria_task_url = ?
       WHERE id = ? AND memoria_task_id IS NULL`,
      [taskId, taskUrl, id],
    );
    return result.changes > 0;
  }

  /**
   * Atomically claim one launch intent and write its durable outbox record.
   *
   * `activeCount` は呼び出し側 (DelegationQueue) が数えた「今も枠を占有している
   * run の数」。ここで status を生に数えてはいけない — spawn 後にプロセスが落ちて
   * も status は 'running' のまま残るため、死んだ run が枠を食い続けて queued が
   * 二度と払い出されなくなる (2026-07-31 に実発生。実稼働 2 本に対し DB 上 142 本
   * が active 扱いになり、上限 4 を超えて完全に停止した)。占有判定は子セッション
   * の生死を知る queue 側にしか行えないので、判定は一箇所に寄せて値だけ受け取る。
   *
   * `activeCount` に関数を渡すと、 claim と同じトランザクションの中で数える (数えてから払い出すまでの
   * 間に別の claim が挟まらない)。 関数は tx の上で DB だけを読み、 DB 以外を待たない。
   * 払い出す drain は workflow worker lease で 1 プロセスに絞られている前提 (bootstrap の producerOnly) も
   * 変わらない。 spec/feature/delegation-coordination.md §6。
   */
  async claimNextQueuedRun(input: {
    owner: string;
    now: number;
    leaseMs: number;
    maxConcurrency: number;
    activeCount: number | ((tx: DbQueryable) => Promise<number>);
  }): Promise<DelegationRunRow | null> {
    return this.db.transaction(async (tx) => {
      let candidate = await queryOne<{ id: string }>(
        tx,
        `SELECT id FROM delegation_runs
         WHERE status = 'launching' AND queue_lease_until <= ?
         ORDER BY created_at ASC, rowid ASC LIMIT 1${dialectOf(tx).forUpdateSkipLocked()}`,
        [input.now],
      );

      if (!candidate) {
        if (input.maxConcurrency > 0) {
          const activeCount = typeof input.activeCount === "number" ? input.activeCount : await input.activeCount(tx);
          if (activeCount >= input.maxConcurrency) return null;
        }
        candidate = await queryOne<{ id: string }>(
          tx,
          `SELECT id FROM delegation_runs WHERE status = 'queued'
           ORDER BY created_at ASC, rowid ASC LIMIT 1${dialectOf(tx).forUpdateSkipLocked()}`,
        );
      }
      if (!candidate) return null;

      const updated = await tx.exec(
        `UPDATE delegation_runs
         SET status = 'launching', queue_owner = ?, queue_lease_until = ?,
             queue_fencing_token = queue_fencing_token + 1
         WHERE id = ? AND (
           status = 'queued' OR (status = 'launching' AND queue_lease_until <= ?)
         )`,
        [input.owner, input.now + input.leaseMs, candidate.id, input.now],
      );
      if (updated.changes !== 1) return null;
      const run = (await findRun(tx, candidate.id))!;
      await tx.exec(
        `INSERT INTO delegation_outbox(
           run_id, kind, payload_json, status, owner, fencing_token, created_at
         ) VALUES (?, 'launch', ?, 'pending', ?, ?, ?)
         ON CONFLICT(run_id, kind) DO UPDATE SET
           payload_json = excluded.payload_json,
           status = 'pending', owner = excluded.owner,
           fencing_token = excluded.fencing_token, delivered_at = NULL`,
        [
          run.id,
          run.queue_payload_json ?? "{}",
          input.owner,
          run.queue_fencing_token ?? 0,
          input.now,
        ],
      );
      return run;
    });
  }

  /**
   * queued run の spawn 試行結果を焼き戻す。 payload は spawn 後に用済みなので落とす
   * (spawn_failed も再試行しないので落とす — 再実行は新しい run として起こす)。
   */
  async markRunSpawned(
    runId: string,
    outcome: RunSpawnOutcome,
    claim?: { owner: string; fencingToken: number },
  ): Promise<DelegationRunRow | null> {
    return this.db.transaction(async (tx) => {
      const row = await findRun(tx, runId);
      if (!row) return null;
      if (row.status === "launching" && !claim) return null;
      const updated = await tx.exec(`
      UPDATE delegation_runs
         SET status = ?,
             target_provider = COALESCE(?, target_provider),
             spawn_pid = ?,
             spawn_command = ?,
             error = ?,
             effort_level = COALESCE(?, effort_level),
             effort_source = COALESCE(?, effort_source),
             effort_bucket = COALESCE(?, effort_bucket),
             effective_model = COALESCE(?, effective_model),
             fast_mode = COALESCE(?, fast_mode),
             spawn_cwd = COALESCE(?, spawn_cwd),
             spawn_branch = COALESCE(?, spawn_branch),
             spawn_worktree_path = COALESCE(?, spawn_worktree_path),
             spawn_worktree_created = COALESCE(?, spawn_worktree_created),
             spawn_worktree_state = COALESCE(?, spawn_worktree_state),
             effort_decision_id = COALESCE(?, effort_decision_id),
             staged_injection = COALESCE(?, staged_injection),
             finished_at = CASE WHEN ? IN ('spawn_failed', 'completed', 'failed') THEN COALESCE(finished_at, ?) ELSE finished_at END,
             queue_payload_json = NULL,
             queue_owner = NULL,
             queue_lease_until = NULL
       WHERE id = ?
         AND (CAST(? AS TEXT) IS NULL OR (status = 'launching' AND queue_owner = ? AND queue_fencing_token = ?))
    `, [
        outcome.status,
        outcome.target_provider ?? null,
        outcome.spawn_pid,
        outcome.spawn_command ? JSON.stringify(outcome.spawn_command) : null,
        outcome.error ?? null,
        outcome.effort_level ?? null,
        outcome.effort_source ?? null,
        outcome.effort_bucket ?? null,
        outcome.effective_model ?? null,
        outcome.fast_mode === undefined ? null : (outcome.fast_mode ? 1 : 0),
        outcome.spawn_cwd ?? null,
        outcome.spawn_branch ?? null,
        outcome.spawn_worktree_path ?? null,
        outcome.spawn_worktree_created === undefined ? null : (outcome.spawn_worktree_created ? 1 : 0),
        outcome.spawn_worktree_state ?? null,
        outcome.effort_decision_id ?? null,
        outcome.staged_injection === undefined ? null : (outcome.staged_injection ? 1 : 0),
        outcome.status,
        Date.now(),
        runId,
        claim?.owner ?? null,
        claim?.owner ?? null,
        claim?.fencingToken ?? null,
      ]);
      if (updated.changes !== 1) return null;
      if (claim) {
        await tx.exec(
          `UPDATE delegation_outbox
           SET status = 'delivered', delivered_at = ?
           WHERE run_id = ? AND kind = 'launch' AND owner = ? AND fencing_token = ?`,
          [Date.now(), runId, claim.owner, claim.fencingToken],
        );
      }
      return findRun(tx, runId);
    });
  }

  async findRun(id: string): Promise<DelegationRunRow | null> {
    return findRun(this.db, id);
  }

  async findRunByTriggeredBy(triggeredBy: string): Promise<DelegationRunRow | null> {
    return queryOne<DelegationRunRow>(
      this.db,
      `SELECT * FROM delegation_runs WHERE triggered_by = ? ORDER BY created_at DESC LIMIT 1`,
      [triggeredBy],
    );
  }

  /**
   * triggered_by が指定 LIKE パターンのいずれかに一致する run の件数。
   *
   * 「1 case あたり 1 日 N 件まで」のような、起動キーの一部だけが分かっている枠の
   * 判定に使う。プロセス内カウンタでは再起動で消えるため、run 行 (永続) を数える。
   * パターンは呼び出し側が組み立てる。`\` を escape 文字として扱うので、id に `%`
   * や `_` が混ざる場合は呼び出し側で escape すること ({@link escapeLikePattern})。
   */
  async countRunsByTriggeredByLike(patterns: readonly string[]): Promise<number> {
    if (patterns.length === 0) return 0;
    const where = patterns.map(() => `triggered_by LIKE ? ESCAPE '\\'`).join(" OR ");
    const row = await queryOne<{ n: number }>(this.db, `SELECT COUNT(*) AS n FROM delegation_runs WHERE ${where}`, patterns);
    return row?.n ?? 0;
  }

  /**
   * Partial report の residual 起動権を原子的に確保する。
   *
   * API 側の read → spawn → update だけでは同時 POST が両方 spawn できるため、
   * source run を一時的に blocked 化して単一 caller だけを通す。queue の launching
   * 状態は queue lease 専用なので流用しない。
   */
  async claimPartialRequeue(runId: string): Promise<DelegationRunRow | null> {
    return this.db.transaction(async (tx) => {
      const updated = await tx.exec(`
        UPDATE delegation_runs
           SET status = 'blocked', error = ?
         WHERE id = ? AND status IN ('pending', 'spawned', 'running')
      `, [PARTIAL_REQUEUE_CLAIM_ERROR, runId]);
      return updated.changes === 1 ? await findRun(tx, runId) : null;
    });
  }

  /** residual 起動失敗時だけ claim 前の状態へ戻し、status retry を可能にする。 */
  async releasePartialRequeueClaim(
    runId: string,
    previousStatus: DelegationRunRow["status"],
    previousError: string | null,
  ): Promise<boolean> {
    const updated = await this.db.exec(`
      UPDATE delegation_runs
         SET status = ?, error = ?
       WHERE id = ? AND status = 'blocked' AND error = ?
    `, [previousStatus, previousError, runId, PARTIAL_REQUEUE_CLAIM_ERROR]);
    return updated.changes === 1;
  }

  /** status を渡すとその状態だけを SQL 側で絞る (未指定は全状態)。 */
  async recentRuns(limit = 100, status?: DelegationRunStatus): Promise<DelegationRunRow[]> {
    if (!status) {
      return this.db.query<DelegationRunRow>(`SELECT * FROM delegation_runs ORDER BY created_at DESC LIMIT ?`, [limit]);
    }
    return this.db.query<DelegationRunRow>(
      `SELECT * FROM delegation_runs WHERE status = ? ORDER BY created_at DESC LIMIT ?`,
      [status, limit],
    );
  }

  async listRunsByParentSession(
    parentSessionId: string,
    limit = 100,
    status?: DelegationRunStatus,
  ): Promise<DelegationRunRow[]> {
    if (!status) {
      return this.db.query<DelegationRunRow>(
        `SELECT * FROM delegation_runs
         WHERE parent_session_id = ?
         ORDER BY created_at DESC LIMIT ?`,
        [parentSessionId, limit],
      );
    }
    return this.db.query<DelegationRunRow>(
      `SELECT * FROM delegation_runs
       WHERE parent_session_id = ? AND status = ?
       ORDER BY created_at DESC LIMIT ?`,
      [parentSessionId, status, limit],
    );
  }

  /** A child may have been delegated more than once, so retain every parent link. */
  async listRunsByChildSession(childSessionId: string, limit = 100): Promise<DelegationRunRow[]> {
    return this.db.query<DelegationRunRow>(
      `SELECT * FROM delegation_runs
       WHERE child_session_id = ?
       ORDER BY created_at DESC LIMIT ?`,
      [childSessionId, limit],
    );
  }

  async claimChildSession(runId: string, childSessionId: string): Promise<DelegationRunRow | null> {
    return this.db.transaction(async (tx) => {
      if (!await findRun(tx, runId)) return null;
      await tx.exec(`
        UPDATE delegation_runs
           SET child_session_id = COALESCE(child_session_id, ?),
               status = CASE
                 WHEN status IN ('pending', 'spawned') THEN 'running'
                 ELSE status
               END
         WHERE id = ?
      `, [childSessionId, runId]);
      return findRun(tx, runId);
    });
  }

  /** Reuse the verified workspace for a new resident request, never a terminal run ID. */
  async reuseRunWorkspace(runId: string, original: DelegationRunRow): Promise<void> {
    await this.db.exec(
      "UPDATE delegation_runs SET spawn_cwd=?,spawn_branch=?,spawn_worktree_path=?,effective_model=? WHERE id=? AND status='running'",
      [original.spawn_cwd ?? null, original.spawn_branch ?? null, original.spawn_worktree_path ?? null, original.effective_model ?? null, runId],
    );
  }

  /**
   * run の状態を変える。 終わった (completed / failed) なら、 その run に結び付く session の Discord の
   * チャンネルを同じトランザクションで ended にする。
   */
  async updateRunStatus(
    runId: string,
    status: DelegationRunRow["status"],
    error?: string | null,
  ): Promise<DelegationRunRow | null> {
    return this.db.transaction(async (tx) => {
      const row = await findRun(tx, runId);
      if (!row) return null;
      await tx.exec(`
        UPDATE delegation_runs
           SET status = ?,
               error = ?,
               finished_at = CASE WHEN ? IN ('completed', 'failed') THEN COALESCE(finished_at, ?) ELSE finished_at END
         WHERE id = ?
      `, [status, error !== undefined ? error : row.error, status, Date.now(), runId]);
      if (status === "completed" || status === "failed") {
        const linkedSessions = await tx.query<{ id: string }>(
          `SELECT id FROM sessions
            WHERE ${dialectOf(tx).jsonValid("metadata")} AND ${dialectOf(tx).jsonText("metadata", "$.delegation_run_id")} = ?`,
          [runId],
        );
        const sessionIds = new Set(linkedSessions.map((session) => session.id));
        if (row.child_session_id) sessionIds.add(row.child_session_id);
        await endDiscordSessionChannelsOn(tx, [...sessionIds]);
      }
      return findRun(tx, runId);
    });
  }
}

// ── トランザクションの中でも外でも使う読み書き (db は口か、 トランザクションの中の口) ──

function findTemplate(db: DbQueryable, id: string): Promise<DelegationTemplateRow | null> {
  return queryOne<DelegationTemplateRow>(db, `SELECT * FROM delegation_templates WHERE id = ?`, [id]);
}

async function findTemplateByCallName(db: DbQueryable, call_name: string): Promise<DelegationTemplateRow | null> {
  const row = await queryOne<DelegationTemplateRow>(db, `SELECT * FROM delegation_templates WHERE call_name = ?`, [call_name]);
  if (row) return row;
  const canonical = canonicalTemplateCallName(call_name);
  if (canonical === call_name) return null;
  return queryOne<DelegationTemplateRow>(db, "SELECT * FROM delegation_templates WHERE call_name = ?", [canonical]);
}

function findRun(db: DbQueryable, id: string): Promise<DelegationRunRow | null> {
  return queryOne<DelegationRunRow>(db, `SELECT * FROM delegation_runs WHERE id = ?`, [id]);
}

/** review_only is a completion-policy input and must stay stable for every unfinished run. */
async function hasUnfinishedRunsForTemplate(db: DbQueryable, templateId: string): Promise<boolean> {
  const row = await queryOne(
    db,
    `SELECT 1 FROM delegation_runs
     WHERE template_id = ? AND status NOT IN ('completed', 'failed')
     LIMIT 1`,
    [templateId],
  );
  return row !== null;
}

async function createTemplate(db: DbQueryable, input: CreateTemplateInput): Promise<DelegationTemplateRow> {
  const id = randomUUID();
  const now = Date.now();
  await db.exec(`
    INSERT INTO delegation_templates(
      id, call_name, title, description, target_provider, model, runtime_options_json,
      prompt_template, input_schema, default_cwd, project, is_active,
      emoji, call_only, forum_tag, review_only, category, sort_order, created_at, updated_at
    ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
  `, [
    id,
    input.call_name,
    input.title,
    input.description ?? "",
    applyDelegationProviderPolicy(input.target_provider),
    input.model ?? null,
    JSON.stringify(normalizeRuntimeOptions(input.runtime_options)),
    input.prompt_template,
    JSON.stringify(input.input_schema ?? []),
    input.default_cwd ?? null,
    input.project ?? null,
    input.is_active === false ? 0 : 1,
    input.emoji ?? "",
    input.call_only ? 1 : 0,
    input.forum_tag ? 1 : 0,
    input.review_only ? 1 : 0,
    input.category ?? DEFAULT_DELEGATION_CATEGORY,
    input.sort_order ?? 1000,
    now,
    now,
  ]);
  return (await findTemplate(db, id))!;
}

async function updateTemplate(
  db: DbQueryable,
  id: string,
  patch: UpdateTemplateInput,
  options: { markPromptEdited?: boolean },
): Promise<DelegationTemplateRow | null> {
  const cur = await findTemplate(db, id);
  if (!cur) return null;
  const nextReviewOnly = patch.review_only === undefined ? cur.review_only : (patch.review_only ? 1 : 0);
  if (nextReviewOnly !== cur.review_only && await hasUnfinishedRunsForTemplate(db, id)) {
    // completion evidence consults this flag. Letting an in-flight implementation run flip it
    // would allow that run to turn off its own branch-evidence requirement through the API.
    throw new Error(REVIEW_ONLY_UNFINISHED_RUN_ERROR);
  }
  const now = Date.now();
  await db.exec(`
    UPDATE delegation_templates SET
      title = ?,
      description = ?,
      target_provider = ?,
      model = ?,
      runtime_options_json = ?,
      prompt_template = ?,
      input_schema = ?,
      default_cwd = ?,
      project = ?,
      is_active = ?,
      emoji = ?,
      call_only = ?,
      forum_tag = ?,
      review_only = ?,
      category = ?,
      sort_order = ?,
      updated_at = ?
    WHERE id = ?
  `, [
    patch.title ?? cur.title,
    patch.description ?? cur.description,
    applyDelegationProviderPolicy(patch.target_provider ?? cur.target_provider),
    patch.model !== undefined ? patch.model : cur.model,
    patch.runtime_options !== undefined ? JSON.stringify(normalizeRuntimeOptions(patch.runtime_options)) : cur.runtime_options_json,
    patch.prompt_template ?? cur.prompt_template,
    patch.input_schema !== undefined ? JSON.stringify(patch.input_schema) : cur.input_schema,
    patch.default_cwd !== undefined ? patch.default_cwd : cur.default_cwd,
    patch.project !== undefined ? patch.project : cur.project,
    patch.is_active === undefined ? cur.is_active : (patch.is_active ? 1 : 0),
    patch.emoji !== undefined ? patch.emoji : cur.emoji,
    patch.call_only !== undefined ? (patch.call_only ? 1 : 0) : cur.call_only,
    patch.forum_tag !== undefined ? (patch.forum_tag ? 1 : 0) : cur.forum_tag,
    patch.review_only !== undefined ? (patch.review_only ? 1 : 0) : cur.review_only,
    patch.category !== undefined ? patch.category : cur.category,
    patch.sort_order !== undefined ? patch.sort_order : cur.sort_order,
    now,
    id,
  ]);
  if (options.markPromptEdited !== false && patch.prompt_template !== undefined && patch.prompt_template !== cur.prompt_template) {
    await db.exec(`INSERT INTO delegation_template_prompt_edits(template_id, updated_at)
      VALUES (?, ?) ON CONFLICT(template_id) DO UPDATE SET updated_at=excluded.updated_at`, [id, now]);
  }
  return findTemplate(db, id);
}

function validateTemplateOverrideScope(kind: DelegationTemplateOverrideScopeKind, key: string): void {
  if (kind !== "platform" && kind !== "site") throw new Error("invalid_override_scope_kind");
  if (!key.trim()) throw new Error("invalid_override_scope_key");
  if (kind === "platform" && key !== "win32" && key !== "darwin") throw new Error("invalid_platform_override_scope_key");
  // Keep site scopes aligned with the authenticated federation site_id shape.
  if (kind === "site" && !/^[a-z0-9][a-z0-9-]{1,63}$/u.test(key)) throw new Error("invalid_site_override_scope_key");
}

function isTerminalStatus(status: DelegationRunRow["status"]): boolean {
  return status === "spawn_failed" || status === "completed" || status === "failed";
}

export function parseInputSchema(json: string): InputSchemaItem[] {
  try {
    const arr = JSON.parse(json);
    if (!Array.isArray(arr)) return [];
    return arr.filter((x): x is InputSchemaItem =>
      x && typeof x === "object" &&
      typeof x.name === "string" &&
      ["string", "number", "boolean"].includes(x.type),
    );
  } catch {
    return [];
  }
}

export function parseRuntimeOptions(json: string | null | undefined): Record<string, unknown> {
  if (!json) return {};
  try {
    return normalizeRuntimeOptions(JSON.parse(json));
  } catch {
    return {};
  }
}

function normalizeRuntimeOptions(value: unknown): Record<string, unknown> {
  if (!value || typeof value !== "object" || Array.isArray(value)) return {};
  return value as Record<string, unknown>;
}
