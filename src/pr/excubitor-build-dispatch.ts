import { z } from "zod";
import { readCloudResponse } from "../cloud-work/artifact-transfer.js";
import { resolveExcubitorManagement } from "../cloud-work/excubitor-management.js";

const RequestId = /^[A-Za-z0-9_-][A-Za-z0-9._-]{0,119}$/;
const BuildReply = z.discriminatedUnion("status", [
  z.object({ status: z.literal("accepted"), operationId: z.string().min(1) }),
  z.object({ status: z.literal("pending"), operationId: z.string().min(1) }),
  z.object({ status: z.literal("unknown"), operationId: z.string().min(1), reason: z.string().nullable().optional() }),
  z.object({ status: z.literal("failed"), operationId: z.string().min(1).optional(), reason: z.string().nullable().optional() }),
  z.object({ status: z.literal("rejected"), operationId: z.string().min(1), reason: z.string().nullable().optional(), verdict: z.unknown() }),
  z.object({ status: z.literal("ingested"), operationId: z.string().min(1), verdict: z.object({ classification: z.string().min(1) }).passthrough() }),
]);

export type BuildDispatchResult = z.infer<typeof BuildReply>
  | { status: "unavailable"; reason: "excubitor_management_unavailable" }
  | { status: "unknown"; reason: "excubitor_dispatch_unconfirmed" };

async function readJson(response: Response, limit: number): Promise<unknown> {
  const bytes = await readCloudResponse(response, limit);
  return JSON.parse(new TextDecoder("utf-8", { fatal: true }).decode(bytes));
}

/** @implements CC-BUILD-PLATFORM-02. Excubitor owns delivery and reconciliation of a saved request ID. */
export function excubitorBuildDispatch(env: NodeJS.ProcessEnv, fetcher: typeof fetch = fetch, action: "dispatch" | "reconcile" = "dispatch"):
  (requestId: string) => Promise<BuildDispatchResult> {
  return async (requestId: string): Promise<BuildDispatchResult> => {
    if (!RequestId.test(requestId)) throw new Error("invalid_build_request_id");
    let endpoint: URL;
    try {
      endpoint = await resolveExcubitorManagement(env, fetcher, response => readJson(response, 2_000_000));
    } catch {
      return { status: "unavailable", reason: "excubitor_management_unavailable" };
    }
    try {
      const response = await fetcher(new URL(`/api/v1/revisor-builds/${encodeURIComponent(requestId)}/${action}`, endpoint), {
        method: "POST", redirect: "error", signal: AbortSignal.timeout(35_000),
        // Excubitor answers 415 (json_required) to any POST without JSON.
        headers: { "content-type": "application/json" }, body: "{}",
      });
      const reply = BuildReply.parse(await readJson(response, 32_768));
      if (response.status === (reply.status === "accepted" ? 202 : 200)) return reply;
    } catch {
      // A lost or malformed response may follow a successful dispatch. Never resend here.
    }
    return { status: "unknown", reason: "excubitor_dispatch_unconfirmed" };
  };
}
