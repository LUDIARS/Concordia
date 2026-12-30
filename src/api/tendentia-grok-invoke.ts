/**
 * `POST /v1/delegation/invoke` のうち、Tendentia が Grok に頼む要求の受付。
 *
 * - 印 (`x-concordia-tendentia-caller`) が付いた要求だけを扱う。付いていない要求には何もしない。
 *   印が違えば、ふつうの要求としても扱わずに断る。
 * - 印が合っても、通すのは決めた 8 つの委託名と決めた欄だけ。上書き・追加の指示・親のセッションなどは受けない。
 * - 起点は `self-automation` のまま (持ち主本人の操作にはしない)。他人や組織が起点の要求は、印があっても `other` のまま断る。
 *
 * @implements spec/feature/tendentia-grok-delegation.md
 */

import type { Context } from "hono";
import type { InvokeInput } from "../delegation/contracts.js";
import { requestKeyRunId } from "../delegation/request-key.js";
import { isTendentiaGrokCallName, TENDENTIA_GROK_PRODUCT } from "../personal-contract/tendentia-grok.js";
import { TENDENTIA_CALLER_TOKEN_HEADER, tendentiaCallerVerified } from "../shared/tendentia-caller-token.js";
import { requestLaunchOrigin, type LaunchOriginRequestDeps } from "./launch-origin-request.js";

const ALLOWED_FIELDS: ReadonlySet<string> = new Set(["call_name", "args", "cwd", "spawn", "request_key", "triggered_by"]);
/** 親のセッションを名乗るヘッダー。Tendentia には頼んだ本人のセッションが無いので、付いていたら断る。 */
const PARENT_HEADERS = ["x-concordia-parent-session-id", "x-concordia-session-id"] as const;
const REQUEST_KEY_PREFIX = "tendentia:";

export type TendentiaInvoke =
  | { kind: "none" }
  | { kind: "refused"; status: 400 | 403; error: string }
  | { kind: "accepted"; input: InvokeInput & { reserved_run_id: string } };

export function readTendentiaInvoke(
  c: Context,
  body: unknown,
  request: { call_name: string; args: Record<string, unknown>; cwd?: string; spawn?: boolean; request_key?: string },
  deps: LaunchOriginRequestDeps & { tendentiaCallerToken?: string | null },
): TendentiaInvoke {
  const presented = c.req.header(TENDENTIA_CALLER_TOKEN_HEADER);
  if (presented === undefined) return { kind: "none" };
  const refuse = (status: 400 | 403, error: string): TendentiaInvoke => ({ kind: "refused", status, error });
  if (!tendentiaCallerVerified(presented, deps.tendentiaCallerToken)) return refuse(403, "tendentia_caller_rejected");
  if (!isTendentiaGrokCallName(request.call_name)) return refuse(403, "tendentia_call_not_allowed");
  const fields = body as Record<string, unknown>;
  if (Object.keys(fields).some((name) => !ALLOWED_FIELDS.has(name))
    || PARENT_HEADERS.some((name) => c.req.header(name) !== undefined)) {
    return refuse(400, "tendentia_field_not_allowed");
  }
  if (request.spawn !== true) return refuse(400, "tendentia_spawn_required");
  if (!request.request_key?.startsWith(REQUEST_KEY_PREFIX)) return refuse(400, "tendentia_request_key_required");
  const origin = requestLaunchOrigin(c, fields, deps).origin === "other" ? "other" : "self-automation";
  return {
    kind: "accepted",
    input: {
      call_name: request.call_name,
      args: request.args,
      cwd: request.cwd,
      spawn: true,
      origin,
      personal_product: TENDENTIA_GROK_PRODUCT,
      triggered_by: "tendentia",
      reserved_run_id: requestKeyRunId(request.request_key),
    },
  };
}
