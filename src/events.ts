/**
 * Concordia event bus (in-process pub/sub).
 *
 * SSE / WS clients が購読する. dispatcher / sweeper / api handlers が emit する.
 *
 * プロセスの外への配信 (spec/feature/kvs-signals.md の SPEC-CC-KVS-EVENT-RELAY): KVS を使うときは、 worker の emit を
 * 中継 (registerRelay) が KVS の pub/sub へ出し、 本体が受けて emitLocal で自分の購読側へ渡す。 出すのは棚卸し
 * (src/kvs/event-relay-inventory.ts) で許可した種類と項目だけ。 受けたイベントと、 別のプロセスから WS で受けたイベントは
 * emitLocal で渡し、 中継へは戻さない (行ったり来たりさせない)。
 */

import type { SessionMessagePayload } from "./shared/session-message-types.js";
import type { TeamCardEventKind } from "./shared/team-cards.js";
import type { InjectionProvenance } from "./shared/injection-provenance.js";
import { createChildLogger } from "./shared/logger.js";

const log = createChildLogger("events");
export type { SessionMessagePayload } from "./shared/session-message-types.js";

/**
 * `session.message` の wire payload。 `session_messages` 行のシリアライズ表現
 * (events.ts は db/ 層に依存できないため独立定義 — 循環 import 回避)。
 */
type ConcordiaEventPayload =
  | { type: "consultation.safety_blocked"; audit_id: string; ts: number }
  /**
   * 組織キー予算の会社・組織の段が上限の 80%・100% に達した知らせ (spec/feature/org-key-budget.md §6.4)。
   * 本社の Discord Bot が持ち主へ DM で送る。 文に金額・割合・人の名前を持たない (CC-OKB-INV-08)。
   */
  | { type: "org_budget.owner_notice"; event_id: string; text: string; ts: number }
  | { type: "session.started";  session_id: string; provider: string; repo_path: string; branch: string | null; ts: number }
  | { type: "session.lost";     session_id: string; ts: number }
  | { type: "session.ended";    session_id: string; ts: number }
  | { type: "session.event";    session_id: string; kind: string; ts: number }
  | { type: "session.task_changed"; session_id: string; previous_task: string | null; current_task: string | null; ts: number }
  | { type: "chat.posted";      message_id: number; channel: string; author_label: string; ts: number; is_actionable: boolean; scope?: "world" | "local"; session_id?: string | null; mention_user_ids?: { discord: string[]; slack: string[] } }
  | { type: "task.enqueued";    session_id: string; task_id: number; kind: string; ts: number }
  | {
      type: "operational.claim.opened";
      target_session_id: string;
      claim_kind: string;
      claim_id: number;
      resource: string;
      branch: string | null;
      note: string;
      conflict_session_ids: string[];
      started_at: number;
      ts: number;
    }
  | {
      type: "operational.claim.released";
      target_session_id: string;
      claim_kind: string;
      claim_id: number;
      resource: string;
      branch: string | null;
      note: string;
      started_at: number;
      ts: number;
    }
  | { type: "skill.snapshot";   skill_name: string; repo_path: string; poison_score: number; growth_score: number; ts: number }
  | { type: "report.generated"; session_id: string; ts: number }
  | { type: "rule.changed";     rule_id: string | null; action: "add" | "remove" | "toggle" | "fire" | "skip" | "error"; ts: number }
  | {
      type: "delegation.templates_changed";
      action: "create" | "import" | "duplicate" | "patch" | "delete";
      template_id: string | null;
      call_name: string | null;
      ts: number;
    }
  | {
      type: "delegation.mirror";
      target_session_id: string;
      run_id: string;
      parent_session_id?: string | null;
      child_session_id: string | null;
      link_side?: "parent" | "child";
      text: string;
      ts: number;
    }
  | {
      type: "delegation.run_changed";
      /** Scheduled/global delegations do not necessarily have a parent session. */
      parent_session_id: string | null;
      run_id: string;
      status: string;
      ts: number;
    }
  | {
      type: "taskflow.user_decision";
      kind: "confirm-queued" | "no-tasks" | "pr-decision" | "impl-unlock" | "question";
      target_session_id: string;
      text: string;
      mention_user_id: string | null;
      ts: number;
    }
  | { type: "taskflow.completion_detected"; session_id: string; pr_number: number | null; outcome: string; decision_id?: number; ts: number }
  | { type: "taskflow.residual_checked"; session_id: string; outcome: "next-task" | "decompose" | "none"; pending_count: number; ts: number }
  | { type: "taskflow.continue_requested"; target_session_id: string; text: string; ts: number }
  | { type: "director.plan_submitted"; target_session_id: string; case_id: string; version: number; markdown: string; ts: number }
  | {
      type: "director.step_changed";
      case_id: string;
      step_id: string;
      status: "pending" | "active" | "blocked" | "completed" | "cancelled";
      previous_status: "pending" | "active" | "blocked" | "completed" | "cancelled";
      ts: number;
    }
  | { type: "team.created"; event_id: string; team_id: string; name: string; slug: string; ts: number }
  | { type: "team.changed"; event_id: string; team_id: string; fields: string[]; ts: number }
  /** 部署の作成・更新・廃止・復帰 (spec/feature/departments.md §7)。 */
  | {
      type: "department.changed";
      event_id: string;
      department_id: string;
      subsidiary_id: string | null;
      action: "created" | "updated" | "archived" | "restored";
      fields: string[];
      ts: number;
    }
  /**
   * 削除済みのプライベート相談チャンネルを作り直す依頼 (tech-consultation.md §7)。 相談の会社 (本社 = null) の
   * Bot だけが元の閲覧者でチャンネルを作り、 残っている会話を再掲する。
   */
  | {
      type: "consultation.channel_restore_requested";
      event_id: string;
      consultation_id: string;
      subsidiary_id: string | null;
      /**
       * rebuild = 削除済みを作り直す / repost = 作り直し済みのチャンネルへ中身を入れ直す /
       * finish = 仕上げ (再開・削除のボタンと書き込みの停止) だけを行う。
       */
      mode: "rebuild" | "repost" | "finish";
      ts: number;
    }
  /** プライベート相談の公開候補 (spec/feature/tech-consultation.md §5)。 Bot が相談チャンネルへ判断カードを出す。 */
  | {
      type: "consultation.proposed";
      event_id: string;
      consultation_id: string;
      publication_id: string;
      channel_id: string;
      /** Tabula の接続先とトークンが設定済みか (未設定なら公開ボタンを出さない)。 */
      tabula_ready: boolean;
      ts: number;
    }
  /** 報告用プライベートチャンネルの作成依頼 (spec/feature/private-channels.md §2)。 本社 Bot が作る。 */
  | { type: "discord.private_channel.requested"; event_id: string; private_channel_id: string; ts: number }
  /** Test フォーラムの閉じたスレッドの一括削除 (revisor-test-forum-sync.md)。 その会社 (本社 = null) の Bot だけが処理する。 */
  | { type: "discord.test_forum.purge_closed_requested"; event_id: string; subsidiary_id: string | null; ts: number }
  | { type: "staff.access_changed"; platform: "discord" | "slack"; ts: number }
  /**
   * チーム面へ載せる本文付きカード。standup / meeting は朝礼・定例 delegation の報告、
   * task-kanban はタスク整理の報告 (いずれも POST /v1/teams/:id/cards、
   * spec/feature/director-workflow.md §2)。question は Director 巡回の人間エスカレーション
   * (spec/feature/director-patrol.md §1.4、Cc 内部からの emit のみ)。
   */
  | { type: "team.card_requested"; team_id: string; kind: TeamCardEventKind; title: string; body: string; ts: number }
  | { type: "inquiry.resolved"; target_session_id: string; category: string; decision: "proceed" | "ask_human" | "self_judge"; supervisor_user_id: string | null; ts: number }
  | { type: "process.started";  process_name: string; pid: number; cwd: string; command: string; ts: number }
  | { type: "process.log";      process_name: string; stream: "stdout" | "stderr" | "event"; line: string; level?: "error" | "warn" | "info"; ts: number }
  | { type: "process.exited";   process_name: string; exit_code: number | null; signal: string | null; ts: number }
  | { type: "stat.collected";   session_id: string; stat_id: number; ts: number }
  /**
   * PR キューが変化した (新規 PR 取り込み or reconcile での状態遷移). Discord の
   * pr-queue チャンネル / WS subscriber が再描画するトリガ. 個別 PR の id は持たず、
   * 受け手は GET /v1/prs を引き直す (キューは小さいので全更新で十分).
   */
  | { type: "pr.changed";       reason: "ingest" | "reconcile" | "full-sync"; ts: number }
  /**
   * 監視ロガーが検知したエラー or Concordia 内部 (Discord 操作等) の失敗.
   * Discord bot が「エラー」 カテゴリの errors チャンネルへ転記する.
   * `source` は発生源ラベル (例 "discord", "vestigium:<service>").
   */
  | { type: "error.reported";   source: string; message: string; detail?: Record<string, unknown>; ts: number }
  /**
   * Instruction pushed at a specific session over its WS. Lictor (or any other
   * WS subscriber with the matching session_id) injects the text into the
   * wrapped TUI as user-typed input. Filtered by WS broadcaster — only
   * clients whose ?session=<id> matches `target_session_id` receive it.
   * `source` is an optional human-readable label (e.g. another role / a script
   * name) for telemetry; not a security boundary.
   */
  // author_label: 人間入力者の表示名 (発言者明示のクロスプラットフォーム・ミラー用)。
  // source が "discord:<uid>:…" / "slack:<uid>:…" の人間メッセージのときに付く。
  | { type: "session.inject";   target_session_id: string; text: string; source: string | null; author_label?: string | null; provenance?: InjectionProvenance; ts: number }
  /**
   * 停滞セッションへ自動確認 (stall nudge) を注入した事実の通知。inject 本文は含めない。
   * WS 購読者向け。Discord へは投稿しない (2026-11-19 neco 指示、
   * src/discord/session-event-discord-policy.ts)。
   */
  | { type: "session.stall_nudged"; target_session_id: string; idle_sec: number; ts: number }
  /**
   * 自動確認の巡回で「人間のやること」が初出・変化 (report) または解消 (resolved) した通知。
   * text は Cc が組み立てた報告本文。メンション先の個人識別子は載せず、Discord bot の
   * 配信境界で解決する (spec/feature/autonomous-work-continuation.md §2)。
   */
  | { type: "session.human_todos_changed"; target_session_id: string; change: "report" | "resolved"; digest: string | null; item_count: number; text: string; ts: number }
  /**
   * One frame from a session's transcript stream. Lictor tails Claude's
   * JSONL session file and POSTs each line (after simplification) as a
   * frame. Forwarded via WS so the Web UI's transcript pane can render
   * live. `kind` is the envelope type (`text` / `tool-use` / `tool-result`
   * / `thinking` / `system` / `meta`); `payload` is opaque (depends on
   * kind). `seq` is per-session monotonic so clients can detect gaps.
   *
   * Session-targeted: only clients with matching `?session=<id>` receive
   * the frame (same WS filter as session.inject).
   */
  | { type: "transcript.frame"; target_session_id: string; seq: number; kind: string; payload: unknown; ts: number }
  /**
   * Tool permission request — Lictor's PreToolUse hook fired and is blocking
   * the wrapped Claude session until the user approves/denies via Web UI.
   * Session-targeted so only clients viewing this session receive it.
   * `tool_input` is a slim preview (kept compact for wire / UI).
   */
  | {
      type: "session.permission_request";
      target_session_id: string;
      request_id: string;
      tool_name: string;
      tool_input: unknown;
      requester_platform?: "discord" | "slack";
      requester_user_id?: string;
      ts: number;
    }
  | {
      type: "question.posted";
      kind?: "question" | "plan_approval";
      provider_request_id?: string;
      target_session_id: string;
      question_id: number;
      question: string;
      /**
       * 旧形式 `string[]` も新形式 `{label, description?}[]` も来うる. consumer は両方扱える前提.
       * (Lictor 経由で来た option は API レイヤで {label, description?} に正規化済み)
       */
      options: Array<string | { label: string; description?: string }>;
      /** 複数選択可か (Discord UI を menu(min1/maxN) に切替)。未指定は単一選択。 */
      multi_select?: boolean;
      /** 委託子セッションの質問のとき、 親 (委託元) セッション。 Discord の面フォールバック先。 */
      parent_session_id?: string;
      /** 同上。 リレー通知の [delegation:<id>] 前置に使う。 */
      delegation_run_id?: string;
      /** この質問の起因者 (直近で指示した人間)。 Discord は @メンションに使う。未取得は省略。 */
      requester_platform?: "discord" | "slack";
      requester_user_id?: string;
      ts: number;
    }
  | {
      type: "question.answered";
      target_session_id: string;
      question_id: number;
      answer_index: number;
      answer_text: string;
      /** 人以外の回答者 (Genius の自動回答など)。人の回答では省略。 */
      answered_by?: "genius";
      /** 人が答えたときの回答者 (入口が gateway の認証済み ID を渡したときだけ)。 */
      answerer?: { platform: "discord" | "slack"; user_id: string };
      ts: number;
    }
  // picker がローカル回答で解決し、リモート回答なしに失効した（Lictor 通知）。
  // Discord/Slack 側はボタン除去に使い、古いボタンの再クリックを防ぐ。
  | { type: "question.resolved"; target_session_id: string; question_id: number; ts: number }
  /**
   * `session_messages` への projector 出力 1 件 (spec/feature/session-message-layer.md §4)。
   * Discord egress (D6) / WebUI (D4) が transcript.frame の代わりにこれを購読して描画する
   * 正本イベント。 `message` は `session_messages` 行そのもの (id 込み)。
   */
  | { type: "session.message"; target_session_id: string; op: "create" | "update"; message: SessionMessagePayload; ts: number }
  /**
   * 未読バッジ更新用の軽量シグナル (全 client へ)。 実際の未読件数は
   * `GET /v1/sessions/:id/messages/unread?client_id=` を client が引き直す。
   */
  | { type: "session.message.summary"; target_session_id: string; latest_id: number; ts: number }
  /**
   * 連合リンク (マルチ拠点) の拠点接続状態変化. 本社側 listener が emit し、
   * WebUI の子会社一覧が再取得トリガに使う.
   */
  | { type: "federation.site.connected";    site_id: string; ts: number }
  | { type: "federation.site.disconnected"; site_id: string; ts: number }
  | { type: "ping";             ts: number };

type ChatEventType =
  | "consultation.safety_blocked"
  | "org_budget.owner_notice"
  | "chat.posted"
  | "operational.claim.opened"
  | "operational.claim.released"
  | "session.inject"
  | "transcript.frame"
  | "session.permission_request"
  | "delegation.mirror"
  | "taskflow.user_decision"
  | "taskflow.continue_requested"
  | "question.posted"
  | "question.answered"
  | "question.resolved";

type CostEventType = "stat.collected";

export type ChatEvent = Extract<ConcordiaEventPayload, { type: ChatEventType }>;
export type CostEvent = Extract<ConcordiaEventPayload, { type: CostEventType }>;
export type CoreEvent = Exclude<ConcordiaEventPayload, ChatEvent | CostEvent>;
export type ConcordiaEvent = CoreEvent | ChatEvent | CostEvent;

/** Returns the session targeted by an event, when it has one. */
export function eventSessionId(event: ConcordiaEvent): string | null {
  switch (event.type) {
    case "session.started":
    case "session.lost":
    case "session.ended":
    case "session.event":
    case "session.task_changed":
      return event.session_id;
    case "transcript.frame":
    case "session.inject":
    case "session.stall_nudged":
    case "session.human_todos_changed":
    case "session.permission_request":
    case "delegation.mirror":
    case "question.posted":
    case "question.answered":
    case "question.resolved":
    case "operational.claim.opened":
    case "operational.claim.released":
    case "session.message":
    case "session.message.summary":
      return event.target_session_id;
    case "chat.posted":
      return event.session_id ?? null;
    default:
      return null;
  }
}

// 戻り値は捨てる。 Promise が返れば reject だけ記録する (emit 参照)。
type Listener = (ev: ConcordiaEvent) => unknown;
type Relay = (ev: ConcordiaEvent) => void;
type InjectGate = (event: Extract<ConcordiaEvent,{type:"session.inject"}>) => boolean | Promise<boolean>;

export class EventBus {
  private listeners = new Set<Listener>();
  private injectGates = new Set<InjectGate>();
  private pending = new Set<Promise<void>>();
  private relays = new Set<Relay>();

  /**
   * inject の関所を足す。 関所は宛先のセッションの状態を DB から読むので非同期 (spec/design/db-port.md)。
   * 実際に届ける直前 (WS の配信) で必ず確かめ直す。 それより前の確かめは、 送らずに済ませるための先回り。
   */
  registerInjectGate(gate: InjectGate): () => void {
    this.injectGates.add(gate);
    return () => { this.injectGates.delete(gate); };
  }

  async canDeliverInject(ev:Extract<ConcordiaEvent,{type:"session.inject"}>):Promise<boolean> {
    for(const gate of [...this.injectGates]) if(!(await gate(ev))) return false;
    return true;
  }
  /** プロセスの外への中継を足す (src/kvs/event-relay.ts)。 emit のたびに呼ぶ。 中継の失敗で emit を止めない。 */
  registerRelay(relay: Relay): () => void {
    this.relays.add(relay);
    return () => { this.relays.delete(relay); };
  }

  emit(ev: ConcordiaEvent): void {
    this.emitLocal(ev);
    for (const relay of this.relays) {
      try {
        relay(ev);
      } catch { /* 中継は投げない作りだが、 念のため emit を止めない */ }
    }
  }

  /** このプロセスの購読側にだけ渡す (中継しない)。 別のプロセスから受けたイベントに使う。 */
  emitLocal(ev: ConcordiaEvent): void {
    for (const l of this.listeners) {
      try {
        // DB の口が非同期になったので、 購読側が Promise を返すことがある。 reject は記録だけして、
        // 未処理の reject でプロセスを落とさない (同期の例外は従来どおり握りつぶす)。
        const result: unknown = l(ev);
        if (result instanceof Promise) {
          const tracked: Promise<void> = result
            .then(() => undefined, (error: unknown) => { log.warn({ err: (error as Error)?.message, type: ev.type }, "async event listener failed"); })
            .finally(() => { this.pending.delete(tracked); });
          this.pending.add(tracked);
        }
      } catch { /* swallow */ }
    }
  }

  /**
   * いま走っている非同期の購読側が終わるまで待つ。 購読側が続けて emit したものも待つ。
   * emit は待たずに返るので、 「emit の結果を確かめる」テストや停止の前の片付けで使う。
   */
  async whenIdle(): Promise<void> {
    while (this.pending.size > 0) await Promise.all([...this.pending]);
  }

  subscribe(l: Listener): () => void {
    this.listeners.add(l);
    return () => { this.listeners.delete(l); };
  }
}

export const eventBus = new EventBus();
