import { makeRawTestDbPort } from "../../tests/helpers/db.js";
import { tmpdir } from "node:os";
import { mkdir, writeFile } from "node:fs/promises";
import { dirname } from "node:path";
import { afterEach, expect, it, vi } from "vitest";
import { createArticleInbox } from "./slack-receipt.js";
import { initializeLedger } from "./article-ledger.js";
import { advanceArticle, type WorkerSettings } from "./article-worker.js";
import { fetchStage } from "./article-stages.js";
import { advanceStage } from "./stage-delegation.js";
afterEach(() => vi.unstubAllGlobals());
it("leaves fetching to a Cc delegation keyed by the article, without calling a model itself", async () => {
    const scope = { id: 7, url: "https://x.com/author/status/123", generation: 0, attempt: 0, root: tmpdir() + "/kf-test-" + Date.now() };
    const cc = vi.fn().mockResolvedValue({ ok: true, run: { id: "r", status: "running", created_at: Date.now() } });
    expect(await advanceStage(cc, fetchStage(scope), "D:/LUDIARS/Concordia")).toBeNull();
    const [path, method, body] = cc.mock.calls[0];
    expect([path, method]).toEqual(["/v1/delegation/invoke", "POST"]);
    expect(body).toMatchObject({ call_name: "grok-knowledge-article", request_key: "knowledge-flow:7:g0:fetch:a0", cwd: "D:/LUDIARS/Concordia" });
});
it("asks Cc to close the run once the saved result is accepted, without launching it again", async () => {
    const scope = { id: 8, url: "https://x.com/author/status/456", generation: 0, attempt: 1, root: tmpdir() + "/kf-test-" + Date.now() };
    const stage = fetchStage(scope);
    await mkdir(dirname(stage.savePath), { recursive: true });
    await writeFile(stage.savePath, "# 題\n\n## 原文\n\n本文\n\n## 要約\n\n要約\n", "utf8");
    const cc = vi.fn().mockResolvedValue({ ok: true, closed: true });
    expect(await advanceStage(cc, stage, "D:/LUDIARS/Concordia")).not.toBeNull();
    expect(cc.mock.calls).toEqual([["/v1/knowledge-flow/runs/complete", "POST", { request_key: "knowledge-flow:8:g0:fetch:a1" }]]);
});
it("does not count the time a delegation waited for a slot toward its timeout", async () => {
    const scope = { id: 9, url: "https://x.com/author/status/789", generation: 0, attempt: 0, root: tmpdir() + "/kf-test-" + Date.now() };
    const now = 10 * 60 * 60 * 1000;
    const cc = vi.fn()
        .mockResolvedValueOnce({ ok: true, reused: true, terminal: false, run: { id: "r", status: "running", created_at: now - 3 * 60 * 60 * 1000 } })
        .mockResolvedValueOnce({ started_at: now - 60 * 1000 });
    expect(await advanceStage(cc, fetchStage(scope), "D:/LUDIARS/Concordia", now)).toBeNull();
    expect(cc.mock.calls.map(call => call[0])).toEqual(["/v1/delegation/invoke", "/v1/knowledge-flow/runs/started?request_key=knowledge-flow%3A9%3Ag0%3Afetch%3Aa0"]);
});
it("closes the abandoned attempt as failed when the delegate ran past the timeout", async () => {
    const scope = { id: 10, url: "https://x.com/author/status/790", generation: 0, attempt: 2, root: tmpdir() + "/kf-test-" + Date.now() };
    const now = 10 * 60 * 60 * 1000;
    const cc = vi.fn()
        .mockResolvedValueOnce({ ok: true, reused: true, terminal: false, run: { id: "r", status: "running", created_at: now - 3 * 60 * 60 * 1000 } })
        .mockResolvedValueOnce({ started_at: now - 20 * 60 * 1000 })
        .mockResolvedValueOnce({ ok: true, closed: true });
    await expect(advanceStage(cc, fetchStage(scope), "D:/LUDIARS/Concordia", now)).rejects.toThrow("Delegation timed out");
    expect(cc.mock.calls[2]).toEqual(["/v1/knowledge-flow/runs/complete", "POST", { request_key: "knowledge-flow:10:g0:fetch:a2", outcome: "failed" }]);
});
it("retains the article identity when Cc is unavailable, and pauses a manually blocked task", async () => {
    const { db, port } = makeRawTestDbPort();
    const cfg: WorkerSettings = { ccUrl: "http://localhost", articleDir: tmpdir() };
    {
        const save = createArticleInbox(port, ["T/C"]);
        await initializeLedger(port);
        await save("T", "e", { user: "U", ts: "1", channel: "C", text: "https://example.org" }, null);
        const http = vi.fn().mockResolvedValueOnce(new Response("", { status: 503 }))
            .mockResolvedValueOnce(Response.json({ reference: "actio:x", actio_status: "open", repo_path: "repo" }))
            .mockResolvedValueOnce(Response.json({ reference: "actio:x", actio_status: "blocked", repo_path: "repo" }));
        vi.stubGlobal("fetch", http);
        await expect(advanceArticle(port, cfg)).rejects.toThrow();
        db.prepare("UPDATE knowledge_flow_jobs SET retry_after=0").run();
        await advanceArticle(port, cfg);
        expect(String(http.mock.calls[0][0])).toBe(String(http.mock.calls[1][0]));
        expect(db.prepare("SELECT state FROM knowledge_flow_articles").get()).toEqual({ state: "open" });
        expect(http).toHaveBeenCalledTimes(3);
    }
});
