import { describe, expect, it, vi } from "vitest";
import { excubitorBuildDispatch } from "./excubitor-build-dispatch.js";

const env = { CONCORDIA_EXCUBITOR_URL: "http://127.0.0.1:17332" };

function makeTransport() {
  return vi.fn<typeof fetch>()
    .mockImplementationOnce(async () => Response.json({ code: "excubitor", port: 17334 }))
    .mockImplementationOnce(async () => Response.json({ service: "excubitor" }));
}

describe("excubitorBuildDispatch", () => {
  it("posts only the saved request ID to the verified management listener", async () => {
    const fetcher = makeTransport().mockImplementationOnce(async () =>
      Response.json({ status: "accepted", operationId: "operation-1" }, { status: 202 }));
    expect(await excubitorBuildDispatch(env, fetcher)("build-1")).toEqual({
      status: "accepted", operationId: "operation-1",
    });
    expect(fetcher.mock.calls.map(([url]) => String(url))).toEqual([
      "http://127.0.0.1:17332/api/v1/services/excubitor",
      "http://127.0.0.1:17334/health",
      "http://127.0.0.1:17334/api/v1/revisor-builds/build-1/dispatch",
    ]);
    expect(fetcher.mock.calls[2]?.[1]).toMatchObject({
      method: "POST", redirect: "error", headers: { "content-type": "application/json" }, body: "{}",
    });
  });

  it("preserves the Linux transport refusal", async () => {
    const refusal = { status: "failed", reason: "codex_cloud_transport_unavailable" };
    const fetcher = makeTransport().mockImplementationOnce(async () => Response.json(refusal));
    expect(await excubitorBuildDispatch(env, fetcher)("build-linux")).toEqual(refusal);
  });

  it("leaves a lost dispatch response unconfirmed without resending", async () => {
    const fetcher = makeTransport().mockRejectedValueOnce(new Error("connection reset"));
    expect(await excubitorBuildDispatch(env, fetcher)("build-1")).toEqual({
      status: "unknown", reason: "excubitor_dispatch_unconfirmed",
    });
    expect(fetcher).toHaveBeenCalledTimes(3);
  });

  it("reconciles using the reconcile route and never falls back to dispatch", async () => {
    const fetcher = makeTransport().mockRejectedValueOnce(new Error("connection reset"));
    expect((await excubitorBuildDispatch(env, fetcher, "reconcile")("build-1")).status).toBe("unknown");
    expect(fetcher.mock.calls.slice(2).map(([url]) => String(url))).toEqual([
      "http://127.0.0.1:17334/api/v1/revisor-builds/build-1/reconcile",
    ]);
  });

  it("makes no dispatch when the listener cannot be verified", async () => {
    const fetcher = vi.fn<typeof fetch>()
      .mockImplementationOnce(async () => Response.json({ code: "excubitor", port: 17334 }))
      .mockImplementationOnce(async () => Response.json({ service: "other" }));
    expect(await excubitorBuildDispatch(env, fetcher)("build-1")).toEqual({
      status: "unavailable", reason: "excubitor_management_unavailable",
    });
    expect(fetcher).toHaveBeenCalledTimes(2);
  });

  it("rejects invalid path input before making requests", async () => {
    const fetcher = vi.fn<typeof fetch>();
    await expect(excubitorBuildDispatch(env, fetcher)("../build-1")).rejects.toThrow("invalid_build_request_id");
    expect(fetcher).not.toHaveBeenCalled();
  });
});
