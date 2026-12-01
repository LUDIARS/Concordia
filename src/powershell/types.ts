/**
 * PowerShell 実行の要求と結果の型 (spec/feature/powershell-runner.md)。
 *
 * @implements CC-PSRUN-01
 */

/** 起動経路。 これ以外の経路 (API・定期実行) は持たない。 */
export type PowerShellRoute = "slash" | "reaction";

/** 実行前の検査で止めた理由の分類。 該当した文字列はここに載せない。 */
export type PowerShellBlockCategory =
  | "credential_prompt"
  | "secret_conversion"
  | "credential_store"
  | "secret_file"
  | "secret_env"
  | "external_transfer"
  | "uninspectable";

export interface PowerShellRequest {
  actor: { platform: "discord" | "slack"; userId: string };
  route: PowerShellRoute;
  /** 子会社 Bot から来た要求か。 */
  subsidiary: boolean;
  command: string;
  origin: { guildId?: string | null; channelId?: string | null; messageId?: string | null };
}

export interface PowerShellExecution {
  exitCode: number | null;
  timedOut: boolean;
  stdout: string;
  stderr: string;
  stdoutTruncated: boolean;
  stderrTruncated: boolean;
  durationMs: number;
}

export type PowerShellOutcome =
  /** 実行する権限が無い。 */
  | { kind: "denied"; reason: string }
  /** 要求を受けられない (空・長すぎ・実行中・設定不備)。 */
  | { kind: "rejected"; reason: string }
  /** 検査で止めた。 */
  | { kind: "blocked"; categories: PowerShellBlockCategory[] }
  /** 起動できなかった。 */
  | { kind: "failed"; reason: string }
  /** 実行した (終了コードは 0 とは限らない)。 出力は伏せ字済み。 */
  | { kind: "completed"; execution: PowerShellExecution };

/** 起動経路 (Discord コマンド / リアクション) が使う口。 */
export interface PowerShellRunnerPort {
  /** この人が実行できるか (監査には残さない。 受付表示の出し分け用)。 */
  canRun(input: Pick<PowerShellRequest, "actor" | "subsidiary">): boolean;
  /** 権限・検査・監査を通して実行する。 */
  run(request: PowerShellRequest): Promise<PowerShellOutcome>;
}
