/**
 * @implements SPEC-CONSULT-PROJECTLESS — bounded dispatch to the consult workspace's fixed link fetcher.
 * Used in-process by the consult API tool fetch_link (src/consultation/api/consult-fetch-link-tool.ts).
 * The CLI-era MCP server and its HTTP gate were removed on 2026-12-06; the caller supplies the gate.
 */
import { dirname, isAbsolute } from "node:path";
import { pathToFileURL } from "node:url";
import { executeNode } from "./command-tools/process.mjs";

export const FETCH_TOOL = "mcp__consult_fetch_link__fetch_link";
const errorResult = text => ({ isError: true, content: [{ type: "text", text }] });

/** No model-provided executable, cwd, flags, env, cache directory or credentials. */
export function validateFetchInput(input) {
  if (!input || typeof input !== "object" || Array.isArray(input)
    || Object.keys(input).length !== 1 || typeof input.url !== "string" || input.url.length > 2048) return false;
  try {
    const url = new URL(input.url);
    return url.protocol === "https:" && !url.username && !url.password && !url.port
      && !/[\r\n\u0000]/.test(input.url);
  } catch { return false; }
}

/** Startup configuration is supplied by Cc, never by the tool caller. Shared classifier keeps Claude parity. */
export async function loadFetchPolicy(script) {
  if (typeof script !== "string" || !isAbsolute(script)
    || !script.replace(/\\/g, "/").endsWith("/_source/tools/fetch-link/fetch-link.mjs")) {
    throw new Error("Consult fetcher configuration is missing or invalid");
  }
  const lib = new URL("./lib/", pathToFileURL(script));
  const { classifyLink } = await import(new URL("classify-url.mjs", lib).href);
  const { loadTrustedSites } = await import(new URL("trusted-sites.mjs", lib).href);
  return url => classifyLink(url, loadTrustedSites());
}

/** One fetch per bridge; time/output limits and process-tree cleanup belong to existing executeNode. */
export function createFetchDispatcher({ script, classify, gate, execute = executeNode }) {
  let busy = false;
  return async (input, { signal } = {}) => {
    if (!validateFetchInput(input)) return errorResult("公開リンクのURLを1つだけ指定してください。");
    if (busy) return errorResult("取得中です。前の取得が終わってから試してください。");
    busy = true;
    try {
      const link = classify(input.url);
      if (link.kind === "unsupported") return errorResult(link.reason);
      if (!await gate(input.url)) return errorResult("相談の取得許可を確認できませんでした。取得は実行していません。");
      if (signal?.aborted) return errorResult("取得を中止しました。");
      // The caller's signal cancels only this child (no process-wide signal is raised or hooked).
      const result = await execute({ cwd: dirname(script), argv: [script, input.url], timeoutMs: 120_000, outputLimit: 1_048_576,
        ...(signal ? { signal } : {}) });
      if (result.reason) return errorResult(`取得を終了しました (${result.reason})。全文を取得できたとは扱わないでください。`);
      if (!result.stdout.trim()) return errorResult("取得結果が返りませんでした。");
      return { ...(result.status === "success" ? {} : { isError: true }), content: [{ type: "text", text: result.stdout }] };
    } catch {
      // Do not expose host paths, credentials or raw child stderr to the conversation.
      return errorResult("公開リンクの取得処理に失敗しました。");
    } finally { busy = false; }
  };
}
