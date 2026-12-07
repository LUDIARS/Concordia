/**
 * 雑談巡回の文章生成の実行先を決める。巡回は Cc 自身の推論 (origin=other) なので、個人契約の残量
 * (週間使用率) では振り分けない。別アカウントのキーの有無だけで決める (separate-account-text-model.ts)。
 * どちらのキーも無ければ起動しない (runClaude が別アカウント未設定として失敗を返す)。
 *
 * 個人契約の残量での振り分けは、持ち主本人のセッション (origin=self) の中だけに限る (neco 決定 2026-12-06、
 * spec/feature/personal-contract-auto-stop.md)。
 *
 * @implements spec/feature/patrol-chat.md CC-PATROL-10
 */
import { createChildLogger } from "../shared/logger.js";
import { runClaude } from "./claude-runner.js";
import { runPatrolCodex } from "./patrol-codex-runner.js";
import type { OneShotRunner } from "./render-patrol.js";
import { separateAccountKeyPresence } from "./separate-account-key.js";
import { separateAccountTextModel } from "./separate-account-text-model.js";

const log = createChildLogger("patrol-text");
export const runPatrolText: OneShotRunner = async (prompt, opts) => {
  const selected = separateAccountTextModel({ tier: "low", keys: separateAccountKeyPresence() });
  const provider = selected?.provider ?? "claude";
  log.info({ provider, model: provider === "codex" ? "luna" : "haiku",
    effort: provider === "codex" ? "high" : null, keyed: selected !== null }, "patrol model selected");
  return provider === "codex"
    ? runPatrolCodex(prompt, opts.timeoutMs)
    : runClaude(prompt, { ...opts, model: "haiku" });
};
