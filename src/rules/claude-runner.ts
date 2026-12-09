/**
 * claude CLI subprocess wrapper.
 *
 * - prompt は stdin で渡す (LUDIARS memo 準拠: 長 prompt の Windows ENAMETOOLONG 回避)
 * - Windows では CLAUDE_CODE_GIT_BASH_PATH が必要 (memo 準拠)
 * - timeout は CONCORDIA_CLAUDE_TIMEOUT_MS env で上書き可、 default 120 秒
 * - 失敗は warn ログ + null 返し (engine 側で skip 扱い)
 * - 認証は別アカウント (組織名義の API キー) に固定する。 `--bare` で起動し、 キーは起動ごとに
 *   `ANTHROPIC_API_KEY` として子にだけ渡す。 キーが無ければ起動せず失敗を返す (個人ログインへ落とさない。
 *   separate-account-auth.ts、 spec/feature/separate-account-one-shot.md)
 * - 組織キーで呼ぶので、 起動の前に最大の費用を組織キー予算の「Cc 自身」の枠に予約し、 終わったら実額で精算する。
 *   予約が通らなければ起動しない。 usage を受けるため出力は json (画像の経路は stream-json) で受け、 呼び出し元へは
 *   最後の回答の文だけを返す (spec/feature/separate-account-one-shot.md §10、 spec/feature/org-key-budget.md §6.2)
 */

import { resolveModel } from "@ludiars/one-shot";
import { access } from "node:fs/promises";
import { createChildLogger } from "../shared/logger.js";
import { recordLocalOneShot } from "../cost/one-shot-recorder.js";
import { resolveClaudeLaunch, type ClaudeLaunch } from "./claude-launch.js";
import { claudeImageInput, claudeImageInputArgs, claudeImageResult } from "./claude-image-input.js";
import {
  redactSecrets,
  separateAccountClaudeLaunch,
  separateAccountUnconfiguredMessage,
  SEPARATE_ACCOUNT_UNCONFIGURED,
  usableSeparateAccountKey,
} from "./separate-account-auth.js";
import { createSeparateAccountConfigDir } from "./separate-account-config-dir.js";
import { claudeJsonOutcome, parseClaudeResultEvent } from "./claude-result.js";
import { orgKeyOneShotBudget } from "./org-key-one-shot-budget-slot.js";
import { selfCaller } from "../org-budget/one-shot-caller.js";
import { claudeOneShotPlan, ONE_SHOT_DISALLOWED_TOOLS } from "../org-budget/one-shot-plan.js";
import { claudeOneShotUsage } from "../org-budget/one-shot-usage.js";
import { emptyOrgKeyCallUsage } from "../org-budget/budget-settlement.js";
import { oneShotRefusalMessage, ORG_KEY_BUDGET_REFUSED, type OneShotTicket } from "../org-budget/org-key-one-shot-budget.js";
import { separateAccountAnthropicKey } from "./separate-account-key.js";
import { spawnSeparateAccountOneShot as spawn } from "./separate-account-spawn.js";
import type { EvaluationImage } from "../team-discussion-conversation/evaluation-evidence.js";

const log = createChildLogger("claude-runner");

/** 見つかった起動先はプロセス内で覚える (高頻度の経路で PATH を毎回探さない)。 見つからない間は毎回探し直す。 */
let claudeLaunchCache: ClaudeLaunch | null = null;
export async function claudeLaunch(): Promise<ClaudeLaunch> {
  if (claudeLaunchCache) return claudeLaunchCache;
  const launch = await resolveClaudeLaunch();
  if (launch.file !== "claude.exe") claudeLaunchCache = launch;
  return launch;
}
const TIMEOUT_MS = Number(process.env.CONCORDIA_CLAUDE_TIMEOUT_MS ?? "120000");

/**
 * Windows の git-bash 候補パス解決結果 (プロセス内メモ化)。
 * runClaude は rule engine / report 生成 / delegation / reaction-workflow から
 * 高頻度に呼ばれるリクエスト経路であり、 existsSync を毎回同期実行しないよう
 * fs/promises 化 + 一度解決した結果をキャッシュする (id 538 A-5 残件対応)。
 * undefined = 未解決、 null = 候補どちらも見つからず (以後探索しない)。
 */
let gitBashPathCache: string | null | undefined;

async function resolveGitBashPath(): Promise<string | null> {
  if (gitBashPathCache !== undefined) return gitBashPathCache;
  const candidates = [
    "C:\\Program Files\\Git\\bin\\bash.exe",
    "C:\\Program Files (x86)\\Git\\bin\\bash.exe",
  ];
  for (const c of candidates) {
    try {
      await access(c);
      gitBashPathCache = c;
      return gitBashPathCache;
    } catch {
      // try next candidate
    }
  }
  gitBashPathCache = null;
  return gitBashPathCache;
}

/** テスト用: メモ化キャッシュをクリアする。 */
export function resetGitBashPathCache(): void {
  gitBashPathCache = undefined;
}

export interface ClaudeRunResult {
  ok: boolean;
  stdout: string;
  stderr: string;
  imageInputUnavailable?: boolean;
  /** 別アカウントのキーが無く起動しなかった (stderr に利用者向けの理由が入る。 キーの値は含まない)。 */
  separateAccountUnconfigured?: boolean;
  /** 組織キー予算で止めて起動しなかった (stderr は `org_key_budget_refused:` で始まる。 金額・上限の値は含まない)。 */
  orgKeyBudgetRefused?: boolean;
  exit_code: number | null;
  duration_ms: number;
}

export interface RunClaudeOptions {
  /** Conversation-only calls have no tools, MCP, skills, hooks or user/project customization. */
  conversationOnly?: boolean;
  /** Multimodal input is available only through the tool-free conversation path. */
  images?: readonly EvaluationImage[];
  /** Persist execution metadata without copying the prompt into the cost ledger. */
  recordPrompt?: boolean;
  signal?: AbortSignal;
  /** `--model` に渡す値 (例 "haiku" / "sonnet" / "claude-opus-5-5")。 未指定で共有ライブラリの既定。 */
  model?: string;
  /** subprocess の working directory。 未指定で Concordia の cwd。 */
  cwd?: string;
  /**
   * agentic に file 書き込み / tool 実行をさせたい時に立てる。 `-p` は非対話なので
   * 権限プロンプトを出せず、 これが無いと write 系は実行されず stdout 出力だけになる。
   * `--dangerously-skip-permissions` を付与する (ローカル信頼自動化前提)。
   */
  dangerouslySkipPermissions?: boolean;
  /** timeout 上書き (ms)。 未指定で CONCORDIA_CLAUDE_TIMEOUT_MS / 120s。 */
  timeoutMs?: number;
  /**
   * 許すツールの名前 (例 Notion コネクタの読み取りツール)。 指定すると組み込みツールを外し、 このツールだけを確認なしで許す
   * (ほかのツールは -p では許可を求められず使えない)。 conversationOnly とは併用しない。
   */
  allowedTools?: readonly string[];
  /**
   * 呼び出しの目的の名前 (組織キー予算のログに使う。 小文字の英数字・`-`・`:`)。 Cc 自身の推論だけに使う (CC-OKB-INV-11)。
   * 省けば `one-shot`。
   */
  purpose?: string;
  /** 道具を使う呼び出しの全体の上限 (USD、 `--max-budget-usd`)。 省けば ONE_SHOT_AGENTIC_BUDGET_USD。 */
  maxBudgetUsd?: number;
}

/** json の出力を持つ上限 (これを超えた出力は result を読めないので usage が分からないものとして精算する)。 */
const JSON_OUTPUT_LIMIT = 8_000_000;
/** 道具を使わない呼び出しで呼び出し元へ返す文の上限。 */
const CONVERSATION_OUTPUT_LIMIT = 16_000;

/**
 * allowedTools を指定したときの claude の引数 (スラッシュコマンドなし・指定ツールだけ許す)。
 * 組み込みツールは外すが、 MCP のツールを含むときは ToolSearch だけ残す。 claude.ai コネクタのツールは
 * 遅延読み込み (ToolSearch で読み込んでから呼ぶ) になるため、 ToolSearch まで外すと接続済みでも呼べない。
 */
export function allowedToolArgs(tools: readonly string[]): string[] {
  const names = tools.map((t) => t.trim()).filter((t) => /^[A-Za-z0-9_.:-]+$/.test(t));
  if (!names.length) return [];
  const needsToolSearch = names.some((t) => t.startsWith("mcp__"));
  const allowed = needsToolSearch && !names.includes("ToolSearch") ? ["ToolSearch", ...names] : names;
  return [needsToolSearch ? "--tools=ToolSearch" : "--tools=", "--disable-slash-commands", "--allowedTools", allowed.join(",")];
}

export type RunClaudeFn = (
  prompt: string,
  opts: { model?: string; timeoutMs?: number },
) => Promise<{ ok: boolean; stdout: string; stderr: string }>;

/**
 * `claude -p` を 1 ショット起動して stdout を返す。
 *
 * - 引数 1 つ (prompt のみ) の旧シグネチャは互換維持 (rules / report 等)。
 * - opts で `--model` / cwd / 権限スキップ / timeout を上書きできる
 *   (reaction-workflow が agentic 記録に使う)。
 */
export async function runClaude(
  prompt: string,
  opts: RunClaudeOptions = {},
): Promise<ClaudeRunResult> {
  const startedAt = Date.now();
  if (opts.signal?.aborted) return { ok: false, stdout: "", stderr: "aborted", exit_code: null, duration_ms: 0 };
  const timeoutMs = opts.timeoutMs ?? TIMEOUT_MS;
  const env: NodeJS.ProcessEnv = { ...process.env };
  // ホワイトリスト方式 (CONCORDIA_HOOK=1) を採用したので、 spawn 先には
  // CONCORDIA_HOOK を伝播させない. 親 process が CONCORDIA_HOOK=1 でも
  // 子 claude CLI には渡さない. 結果、 子の hook は no-op になり Concordia
  // と無関係に動く.
  delete env.CONCORDIA_HOOK;

  if (process.platform === "win32" && !env.CLAUDE_CODE_GIT_BASH_PATH) {
    const resolved = await resolveGitBashPath();
    if (resolved) env.CLAUDE_CODE_GIT_BASH_PATH = resolved;
  }

  // Shared launch resolution avoids cmd.exe ownership and shell quoting.
  // npm 版 (claude.cmd のみ) の拠点では shim の起動先を Node で直接起動する。
  const launch = await claudeLaunch();
  const images = opts.conversationOnly && opts.images?.length ? opts.images : undefined;

  const claudeArgs = ["-p"];
  if (opts.conversationOnly) claudeArgs.push("--tools=", "--strict-mcp-config", "--disable-slash-commands", "--safe-mode");
  else if (opts.allowedTools?.length) claudeArgs.push(...allowedToolArgs(opts.allowedTools));
  if (images) claudeArgs.push(...claudeImageInputArgs);
  if (opts.dangerouslySkipPermissions && !opts.conversationOnly) claudeArgs.push("--dangerously-skip-permissions");

  // 別アカウントのキーが無ければ起動しない (fail-closed)。 その PC の CLI ログイン (個人契約) では動かさない。
  const apiKey = usableSeparateAccountKey(separateAccountAnthropicKey());
  if (!apiKey) {
    const reason = separateAccountUnconfiguredMessage("claude");
    log.warn({ reason: SEPARATE_ACCOUNT_UNCONFIGURED }, "claude one-shot stopped: separate account API key is not configured");
    recordClaudeOneShot(prompt, opts, [], { startedAt, status: "error", exit_code: null, duration_ms: 0, error: SEPARATE_ACCOUNT_UNCONFIGURED });
    return { ok: false, stdout: "", stderr: reason, separateAccountUnconfigured: true, exit_code: null, duration_ms: 0 };
  }
  // 設定フォルダは起動ごとに空のものを作り、 終わったら消す (利用者の ~/.claude を読ませない)。
  const configDir = await createSeparateAccountConfigDir();
  const account = separateAccountClaudeLaunch({ apiKey, args: claudeArgs, env, configDir: configDir.path });
  if (!account.ok) {
    await configDir.dispose();
    return { ok: false, stdout: "", stderr: account.message, separateAccountUnconfigured: true, exit_code: null, duration_ms: 0 };
  }
  const secrets = [apiKey];

  let model: string;
  try {
    model = resolveModel(opts.model, "claude");
  } catch (e) {
    await configDir.dispose();
    return { ok: false, stdout: "", stderr: (e as Error).message, exit_code: null, duration_ms: 0 };
  }
  opts = { ...opts, model };
  // 組織キー予算: 呼ぶ前に最大の費用を「Cc 自身」の枠に予約する。 通らなければ起動しない (個人のログインへ落とさない)。
  const toolsAllowed = !opts.conversationOnly;
  let plan;
  try {
    plan = claudeOneShotPlan({ model, prompt, imageCount: images?.length ?? 0, toolsAllowed, agenticBudgetUsd: opts.maxBudgetUsd });
  } catch (e) {
    log.warn({ err: (e as Error).message }, "claude one-shot plan failed");
    plan = null;
  }
  const budget = orgKeyOneShotBudget();
  const begun = budget
    ? await budget.begin({ caller: selfCaller(opts.purpose), vendor: "anthropic", model, estimate: plan?.estimate ?? null, timeoutMs })
    : { ok: false as const, reason: "budget_unavailable" as const, message: oneShotRefusalMessage("budget_unavailable") };
  if (!begun.ok || !plan) {
    await configDir.dispose();
    const message = begun.ok ? oneShotRefusalMessage("uncountable") : begun.message;
    if (begun.ok) await begun.ticket.settle({ model, usage: null });
    log.warn({ reason: ORG_KEY_BUDGET_REFUSED }, "claude one-shot stopped by the organization key budget");
    recordClaudeOneShot(prompt, opts, secrets, { startedAt, status: "error", exit_code: null, duration_ms: 0, error: message.split(":", 2).join(":") });
    return { ok: false, stdout: "", stderr: message, orgKeyBudgetRefused: true, exit_code: null, duration_ms: 0 };
  }
  const ticket: OneShotTicket = begun.ticket;
  const launchArgs = [...account.args, "--max-budget-usd", plan.cliBudgetUsd];
  if (!images) launchArgs.push("--output-format", "json");
  if (toolsAllowed) launchArgs.push("--disallowedTools", ONE_SHOT_DISALLOWED_TOOLS.join(","));
  const launchEnv: NodeJS.ProcessEnv = { ...account.env, CLAUDE_CODE_MAX_OUTPUT_TOKENS: String(plan.maxOutputTokens) };
  let settlement: Promise<void> | null = null;
  /**
   * 出力の result から usage を読んで精算する (1 回だけ)。 読めなければ見積もり額のまま `estimated`。
   * raw が null は「起動できず API を呼んでいない」(0 で精算)。
   */
  const settleFrom = (raw: string | null): void => {
    if (settlement) return;
    const event = raw === null ? null : parseClaudeResultEvent(raw);
    const used = raw === null
      ? { model, usage: emptyOrgKeyCallUsage() }
      : event ? claudeOneShotUsage(event, model) : null;
    settlement = ticket.settle({ model: used?.model ?? model, usage: used?.usage ?? null });
  };

  const run = new Promise<ClaudeRunResult>((resolve) => {
    let out = "";
    let err = "";
    let timer: NodeJS.Timeout | null = null;
    let resolved = false;

    const file = launch.file;
    const args = [...launch.prefixArgs, ...launchArgs, "--model", model];

    let child;
    let abortListener: (() => void) | undefined;
    const detachAbort = () => { if (abortListener) opts.signal?.removeEventListener("abort", abortListener); };
    try {
      child = spawn(file, args, { env: launchEnv, cwd: opts.cwd });
    } catch (e) {
      log.warn({ err: (e as Error).message }, "spawn claude failed");
      // 起動できなかった (API を呼んでいない) ので 0 で精算する。
      settleFrom(null);
      recordClaudeOneShot(prompt, opts, secrets, {
        startedAt,
        status: "error",
        exit_code: -1,
        duration_ms: Date.now() - startedAt,
        error: (e as Error).message,
      });
      resolve({
        ok: false,
        stdout: "",
        stderr: (e as Error).message,
        exit_code: -1,
        duration_ms: Date.now() - startedAt,
      });
      return;
    }

    child.stdout.setEncoding("utf8").on("data", (chunk: string) => {
      out = images ? (out + chunk).slice(-256_000) : (out + chunk).slice(0, JSON_OUTPUT_LIMIT);
    });
    child.stderr.setEncoding("utf8").on("data", (chunk: string) => {
      err = opts.conversationOnly ? (err + chunk).slice(0, 4_000) : err + chunk;
    });
    child.stdin.on("error", () => {
      // An older CLI can close stdin while the image payload is still being written. The close event handles its result.
    });

    abortListener = () => {
      if (resolved) return;
      resolved = true;
      if (timer) clearTimeout(timer);
      detachAbort();
      try { child.kill("SIGKILL"); } catch { /* already stopped */ }
      settleFrom(out);
      resolve({ ok: false, stdout: "", stderr: "aborted", exit_code: null, duration_ms: Date.now() - startedAt });
    };

    child.on("error", (e) => {
      if (resolved) return;
      resolved = true;
      detachAbort();
      if (timer) clearTimeout(timer);
      log.warn({ err: e.message }, "claude CLI error");
      settleFrom(out);
      recordClaudeOneShot(prompt, opts, secrets, {
        startedAt,
        status: "error",
        exit_code: -1,
        duration_ms: Date.now() - startedAt,
        error: e.message,
      });
      resolve({
        ok: false,
        stdout: out,
        stderr: e.message,
        exit_code: -1,
        duration_ms: Date.now() - startedAt,
      });
    });

    child.on("close", (code) => {
      if (resolved) return;
      resolved = true;
      detachAbort();
      if (timer) clearTimeout(timer);
      settleFrom(out);
      const imageResult = images ? claudeImageResult(out, err) : undefined;
      const jsonResult = images ? undefined : claudeJsonOutcome(out, code);
      const ok = code === 0 && (imageResult?.ok ?? jsonResult?.ok ?? true);
      const text = imageResult?.stdout ?? jsonResult?.stdout ?? out;
      recordClaudeOneShot(prompt, opts, secrets, {
        startedAt,
        status: ok ? "ok" : "error",
        exit_code: code,
        duration_ms: Date.now() - startedAt,
      });
      resolve({
        ok,
        stdout: opts.conversationOnly ? text.slice(0, CONVERSATION_OUTPUT_LIMIT) : text,
        stderr: images ? "" : [err, jsonResult?.errorText ?? ""].filter(Boolean).join("\n"),
        ...(imageResult?.imageInputUnavailable ? { imageInputUnavailable: true } : {}),
        exit_code: code,
        duration_ms: Date.now() - startedAt,
      });
    });

    opts.signal?.addEventListener("abort", abortListener, { once: true });
    if (opts.signal?.aborted) { abortListener(); return; }

    timer = setTimeout(() => {
      if (resolved) return;
      log.warn({ duration_ms: Date.now() - startedAt }, "claude CLI timeout, killing");
      try { child.kill("SIGKILL"); } catch { /* swallow */ }
      resolved = true;
      settleFrom(out);
      detachAbort();
      recordClaudeOneShot(prompt, opts, secrets, {
        startedAt,
        status: "timeout",
        exit_code: -1,
        duration_ms: Date.now() - startedAt,
      });
      resolve({
        ok: false,
        stdout: "",
        stderr: (images ? "" : err) + "\n[concordia] killed: timeout",
        exit_code: -1,
        duration_ms: Date.now() - startedAt,
      });
    }, timeoutMs);

    try {
      child.stdin.end(images ? claudeImageInput(prompt, images) : prompt);
    } catch (e) {
      log.warn({ err: (e as Error).message }, "claude CLI stdin write failed");
    }
  });
  // CLI の出力 (認証エラーの文言を含む) からキーを伏せてから返す。 設定フォルダは全経路で消す。
  try {
    const result = await run;
    return { ...result, stdout: redactSecrets(result.stdout, secrets), stderr: redactSecrets(result.stderr, secrets) };
  } finally {
    // 精算 (台帳に 1 行・予約を消す・しきい値の見回り) を待ってから返す。 失敗しても投げない (予約は期限で台帳へ移る)。
    if (!settlement) settlement = ticket.settle({ model, usage: null });
    await settlement;
    await configDir.dispose();
  }
}

function recordClaudeOneShot(
  prompt: string,
  opts: RunClaudeOptions,
  secrets: readonly string[],
  result: {
    startedAt: number;
    status: "ok" | "error" | "timeout";
    exit_code: number | null;
    duration_ms: number;
    error?: string;
  },
): void {
  void recordLocalOneShot({
    ts: result.startedAt,
    service: "concordia",
    provider: "claude",
    command: "claude -p",
    model: opts.model ?? null,
    cwd: opts.cwd ?? process.cwd(),
    prompt: opts.recordPrompt === false ? "" : redactSecrets(prompt, secrets),
    status: result.status,
    exit_code: result.exit_code,
    duration_ms: result.duration_ms,
    metadata_json: JSON.stringify({
      dangerouslySkipPermissions: opts.dangerouslySkipPermissions === true,
      timeoutMs: opts.timeoutMs,
      error: result.error === undefined ? undefined : redactSecrets(result.error, secrets),
    }),
  });
}

/**
 * AI 出力 (テキスト) から 1 つの JSON object を抽出する.
 * 出力に余計な前置きがある可能性も考慮して、 最初の {…} ブロックを正規表現で拾う.
 */
export function extractJson(text: string): unknown | null {
  const trimmed = text.trim();
  // 直接 JSON
  if (trimmed.startsWith("{")) {
    try { return JSON.parse(trimmed); } catch { /* fall through */ }
  }
  // ``` で囲まれた JSON block
  const fence = /```(?:json)?\s*([\s\S]*?)```/.exec(text);
  if (fence) {
    try { return JSON.parse(fence[1].trim()); } catch { /* fall through */ }
  }
  // 任意の {} ブロック
  const m = /\{[\s\S]*\}/.exec(text);
  if (m) {
    try { return JSON.parse(m[0]); } catch { return null; }
  }
  return null;
}
