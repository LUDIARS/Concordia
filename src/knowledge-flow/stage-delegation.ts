/**
 * ナレッジフローの 1 段階 (本文取得・裏付け検索・評価) を Cc の委託で進める (spec/feature/slack-knowledge-flow.md KF-8)。
 *
 * 状態は二重に持たない。
 * - 委託の実行状況の正本は Cc の run。 run id は request_key から Cc が決めるので、 ワーカーは保存しない
 * - 結果の正本は保存先のファイル。 ファイルがあって形が正しければ、 その段階は済んでいる
 * ワーカーが判断するのは、 結果を受け入れるか・まだ待つか・失敗として数えるか だけ。
 */

import { readFile } from "node:fs/promises";
import { z } from "zod";

/** 委託の結果を待つ上限 (ミリ秒)。 待ち行列にいる間は数えない。 超えたら失敗として数える。 */
export const STAGE_TIMEOUT_MS = 15 * 60 * 1000;

export type CcRequest = (path: string, method?: string, body?: unknown) => Promise<unknown>;

export interface StageRequest<T> {
    /** 同一キー。 記事・世代・段階・試行回から決める。 */
    key: string;
    callName: string;
    args: Record<string, string>;
    /** 委託先が結果を書くファイル。 */
    savePath: string;
    /** 保存された結果を読む。 形が違えば null (書きかけ・失敗)。 */
    parse(text: string): T | null;
}

const invoked = z.object({
    ok: z.literal(true),
    reused: z.boolean().optional(),
    terminal: z.boolean().optional(),
    run: z.object({ id: z.string().min(1), status: z.string(), created_at: z.number() }),
});

async function savedResult<T>(request: StageRequest<T>): Promise<T | null> {
    const text = await readFile(request.savePath, "utf8").catch(() => null);
    return text === null ? null : request.parse(text);
}

/**
 * 段階の結果を返す。 まだ無ければ委託を起動して (起動済みなら Cc の run を見て) null を返す。
 * 委託が結果なしで終わった・時間切れは例外 (呼び出し元が失敗として数え、 次の試行回で新しいキーを使う)。
 */
export async function advanceStage<T>(cc: CcRequest, request: StageRequest<T>, cwd: string, now = Date.now()): Promise<T | null> {
    const saved = await savedResult(request);
    if (saved !== null) {
        // 結果を受け入れたので run を閉じさせる。 委託先は完了報告をせず入力待ちで残り、
        // 閉じないと実行枠を塞ぎ続ける。 終わった run・知らないキーには Cc が何もしない (冪等)。
        await cc("/v1/knowledge-flow/runs/complete", "POST", { request_key: request.key });
        return saved;
    }
    // cwd は Cc が記事 task の照会で返す作業ディレクトリ (/v1/knowledge-flow の repo_path)。
    const response = invoked.parse(await cc("/v1/delegation/invoke", "POST", {
        call_name: request.callName, args: request.args, spawn: true, cwd,
        origin: "self-automation", triggered_by: "knowledge-flow", request_key: request.key,
    }));
    if (!response.reused) return null;
    if (response.terminal) {
        // 終わった直後に書かれた結果を取りこぼさない。
        const late = await savedResult(request);
        if (late !== null) return late;
        throw new Error("Delegation ended without a saved result");
    }
    if (response.run.status === "queued" || now - response.run.created_at <= STAGE_TIMEOUT_MS) return null;
    // 実行枠を待った時間は数えない。 委託先が動き始めた時刻 (子セッションの開始) から測る。
    const started = startedView.parse(await cc("/v1/knowledge-flow/runs/started?" + new URLSearchParams({ request_key: request.key })));
    if (started.started_at === null || now - started.started_at <= STAGE_TIMEOUT_MS) return null;
    // この試行は捨てる。 次の試行は別のキーで起動するので、 この run を閉じて委託先を止めさせる。
    await cc("/v1/knowledge-flow/runs/complete", "POST", { request_key: request.key, outcome: "failed" });
    throw new Error("Delegation timed out");
}

const startedView = z.object({ started_at: z.number().nullable() });
