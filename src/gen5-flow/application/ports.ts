/**
 * Gen5 の流れの状態が読む口 (spec/feature/gen5-flow-status.md)。 実装は adapters/。
 * どの口も読めなければ throw する。 use case が源ごとに捕まえて error に写す。
 * 理由を区別したいときは Gen5SourceFailure を投げる。
 */
import type { ProjectCodeCandidate } from "../../playtest-review/project-code.js";
import type { Gen5Signal } from "../domain/status.js";

export type Gen5SourceErrorCode =
  | "signals_unavailable"
  | "excubitor_unavailable"
  | "actio_binding_missing"
  | "actio_binding_ambiguous"
  | "actio_unavailable";

export interface Gen5SourceError {
  code: Gen5SourceErrorCode;
  message: string;
}

/** 理由の種類と、 外へ出してよい短い説明を持つ失敗。 これ以外の例外は既定の code と固定文に写す。 */
export class Gen5SourceFailure extends Error {
  constructor(readonly code: Gen5SourceErrorCode, message: string) {
    super(message);
    this.name = "Gen5SourceFailure";
  }
}

/** 登録プロジェクト (Cc の project-code registry)。 */
export interface Gen5ProjectRegistry {
  list(): readonly ProjectCodeCandidate[];
}

/** 変更列と受付台帳から、 このプロジェクトのシグナルを読む。 */
export interface Gen5SignalSource {
  signals(projectCode: string, registered: readonly ProjectCodeCandidate[]): Promise<Gen5Signal[]>;
}

export interface Gen5ServiceSource {
  services(): Promise<Array<{ code: string; name: string; state: string }>>;
}

export interface Gen5ActioTask {
  id: string;
  title: string;
  status: string;
  executor_type: string | null;
  sprint_id: string | null;
  updated_at: string | null;
}

export interface Gen5ActioTaskSource {
  /** projectName は登録の project (binding の絞り込みに使う)。 */
  openTasks(projectCode: string, projectName: string): Promise<{ tasks: Gen5ActioTask[]; truncated: boolean }>;
}
