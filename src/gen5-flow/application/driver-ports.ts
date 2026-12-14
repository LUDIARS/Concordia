/**
 * Gen5 の送り手 (C2) が使う口 (spec/feature/gen5-flow-driver.md)。 実装は adapters/。
 * 状態を読む口 (ports.ts、 契約 C1) とは別にする: こちらは書く・起動する側。
 */
import type { Gen5CalliopeOutputs, Gen5CalliopeSkillName, Gen5PoTriage, Gen5SpecSync } from "../domain/calliope-skills.js";
import type { Gen5JobKind } from "../domain/driver-keys.js";
import type { Gen5ProjectConfig, Gen5ReplayConfig } from "../domain/project-config.js";

/** 変更列の 1 件 (送り手が反応に使う列だけ)。 */
export interface Gen5ObservedEvent {
  event_key: string;
  source: string;
  kind: string;
  project_code: string;
  target_key: string | null;
  origin: string;
  summary: string;
  ref_url: string | null;
}

/** Gen5 が有効な登録プロジェクト。 */
export interface Gen5EnabledProject {
  code: string;
  /** 登録の project 名 (Actio の binding の絞り込みに使う)。 */
  name: string;
  /** 登録の本体 checkout (ux_sources の相対パスの起点)。 */
  repoPath: string | null;
  config: Gen5ProjectConfig;
}

export interface Gen5ProjectDirectory {
  /** 送信元の綴り (例 `ice`) を登録コードへ寄せ、 Gen5 が有効ならその設定。 無効・未登録は null。 */
  byCode(raw: string): Gen5EnabledProject | null;
  /** リポジトリ (URL / owner/repo) から登録プロジェクトへ。 Gen5 が無効・未登録は null。 */
  byRepository(repository: string): Gen5EnabledProject | null;
}

/** Cc が自分で積む記録 (source = cc)。 同じ event_key は積まない。 */
export interface Gen5EventInput {
  event_key: string;
  kind: string;
  project_code: string;
  target_key: string | null;
  origin: "ai" | "system";
  summary: string;
  ref_url?: string | null;
}

export interface Gen5EventWriter {
  /** 積んだら true、 既にあれば false。 */
  record(input: Gen5EventInput): Promise<boolean>;
}

/** 段階と周回の判定・ジョブの元の記録の読み取り。 */
export interface Gen5StageLedger {
  latestSummary(projectCode: string, kind: string): Promise<string | null>;
  hasEvent(eventKey: string): Promise<boolean>;
  findEvent(eventKey: string): Promise<Gen5ObservedEvent | null>;
}

export type Gen5JobState = "pending" | "running" | "done" | "failed";

export interface Gen5Job {
  key: string;
  kind: Gen5JobKind;
  project_code: string;
  origin_key: string;
  state: Gen5JobState;
  attempts: number;
  next_attempt_at: number;
  /** ジョブごとの途中の結果 (JSON)。 振り分けの判断など、 再起動後に作り直さないもの。 */
  payload: string | null;
  last_error: string | null;
}

export interface Gen5JobStore {
  /** 新しく積んだら true。 同じキーがあれば何もしない。 */
  enqueue(job: { key: string; kind: Gen5JobKind; project_code: string; origin_key: string; payload?: string | null }, now: number): Promise<boolean>;
  due(kinds: readonly Gen5JobKind[], now: number, limit: number): Promise<Gen5Job[]>;
  /** pending → running。 取れたら true (同時に 2 か所で走らせない)。 */
  claim(key: string, now: number): Promise<boolean>;
  finish(key: string, state: "done" | "failed", now: number, patch?: { payload?: string | null; last_error?: string | null }): Promise<void>;
  /** running → pending に戻して next_attempt_at に再試行。 */
  retry(key: string, nextAttemptAt: number, now: number, patch: { attempts: number; payload?: string | null; last_error: string | null }): Promise<void>;
  /** 起動時: 前のプロセスが running のまま残したジョブを pending に戻す (attempts を 1 足す)。 */
  recoverRunning(now: number): Promise<number>;
}

export interface Gen5TideView {
  slug: string;
  title: string | null;
  state: string | null;
}

export type Gen5ConfluxProposeResult =
  | { kind: "created" | "resent" }
  | { kind: "capacity_reached"; message: string }
  | { kind: "tide_closed"; message: string }
  | { kind: "rejected"; message: string };

export type Gen5ConfluxWriteResult = { ok: true } | { ok: false; message: string };

export interface Gen5ConfluxPort {
  tides(confluxProject: string): Promise<Gen5TideView[]>;
  /** 新しい潮流を開く。 既にあれば (duplicate_tide) ok として返す。 */
  openTide(confluxProject: string, input: { slug: string; title: string; concept: string }): Promise<Gen5ConfluxWriteResult>;
  propose(input: {
    proposalId: string; projectCode: string; title: string; summary: string; evidence: string[]; targetTide: string;
  }): Promise<Gen5ConfluxProposeResult>;
  closeTide(confluxProject: string, slug: string, reason: string): Promise<Gen5ConfluxWriteResult>;
}

/** Calliope のスキルの 1 回の実行結果。 refused は T9a で断られた (個人ログインへ落とさない)。 */
export type Gen5CalliopeResult<N extends Gen5CalliopeSkillName> =
  | { ok: true; value: Gen5CalliopeOutputs[N] }
  | { ok: false; kind: "refused" | "invalid" | "unavailable"; reason: string };

export interface Gen5Calliope {
  run<N extends Gen5CalliopeSkillName>(name: N, materials: ReadonlyArray<{ heading: string; body: string }>): Promise<Gen5CalliopeResult<N>>;
}

export interface Gen5UxSource {
  path: string;
  text: string;
}

export interface Gen5UxSourceReader {
  read(project: Gen5EnabledProject): Promise<Gen5UxSource[]>;
}

/** Praeforma への仕様の同期 (同期的に結果を待つ)。 */
export type Gen5SpecSyncResult =
  | { ok: true; fragmentId: string; reconstructionId: string; changeCount: number }
  | { ok: false; reason: string };

export interface Gen5SpecSyncPort {
  sync(praeformaProject: string, input: { sourceEventId: string; content: string }): Promise<Gen5SpecSyncResult>;
}

export type Gen5ActioTaskResult =
  | { ok: true; taskId: string }
  | { ok: false; retryable: boolean; reason: string };

export interface Gen5ActioTaskWriter {
  create(project: Gen5EnabledProject, input: { sourceRef: string; title: string; description: string }): Promise<Gen5ActioTaskResult>;
}

/** Actio のタスクを Cc が実装させるセッションの起動 (ステップ 7、 D21・D28)。 */
export interface Gen5ImplementRequest {
  /** 作業ブランチ (再起動しても同じ元の記録からは同じ名前)。 */
  branch: string;
  /** 起動時に渡す指示 (タスクの中身と手順)。 */
  prompt: string;
  /** T9a に名乗る個人プロダクトの名前 (ソロモード)。 組織モードは null。 */
  personalProduct: string | null;
}

export type Gen5ImplementLaunchResult =
  | { ok: true; branch: string }
  /** refused: T9a が断った (個人ログインへ落とさない)。 unavailable: 起動できなかった (再試行する)。 invalid: 設定が足りない。 */
  | { ok: false; kind: "refused" | "unavailable" | "invalid"; reason: string };

export interface Gen5ImplementLauncher {
  launch(project: Gen5EnabledProject, request: Gen5ImplementRequest): Promise<Gen5ImplementLaunchResult>;
}

export interface Gen5ReplayOutcome {
  exitCode: number | null;
  timedOut: boolean;
  /** 起動できなかったときの短い理由。 */
  error: string | null;
}

export interface Gen5ReplayLauncher {
  run(config: Gen5ReplayConfig, signal: AbortSignal): Promise<Gen5ReplayOutcome>;
}

/** 振り分けジョブの途中の結果 (payload)。 段ごとに埋まり、 再試行では埋まった段を飛ばす。 */
export interface Gen5ProposalProgress {
  triage: Gen5PoTriage;
  /** 閉じる候補を Conflux へ送り終えたか。 */
  closed: boolean;
  /** 振り分け先の潮流を確かめた (既にある・開いた) か。 */
  tide_ready: boolean;
  /** Praeforma へ同期した結果。 */
  spec: (Pick<Gen5SpecSync, "title"> & { fragmentId: string; reconstructionId: string }) | null;
}
