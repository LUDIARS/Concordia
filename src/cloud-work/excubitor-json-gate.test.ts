import type { AddressInfo } from "node:net";
import { serve, type ServerType } from "@hono/node-server";
import { Hono } from "hono";
import { afterEach, describe, expect, it } from "vitest";
import { excubitorBuildDispatch } from "../pr/excubitor-build-dispatch.js";
import { awsExcubitorTransport } from "./aws-excubitor.js";

const operation = "cf00fb85-4ded-40b0-8bcb-99abbcde865d";
const job = {
  operation_id: operation, job_id: "cc-key", target_id: "host", runner: "run", kind: "ec2",
  deadline: "2026-11-21T03:00:00Z", submission: "accepted", release: "requested", provider_state: "running",
  containers: [], observed_at: "2026-11-21T02:55:00Z", stop_requested_at: "2026-11-21T02:56:00Z", issue: null,
};

let server: ServerType | undefined;
afterEach(async () => {
  await new Promise<void>(done => { server ? server.close(() => done()) : done(); });
  server = undefined;
});

/** A loopback Excubitor with the same JSON gate as its local-browser-guard. Only a real listener shows that a POST without a body is refused. */
async function fakeExcubitor(stopStatus: 200 | 202 = 202) {
  const accepted: string[] = [];
  const refused: string[] = [];
  let port = 0;
  const app = new Hono();
  app.use("/api/*", async (c, next) => {
    if (!["GET", "HEAD", "OPTIONS"].includes(c.req.method) && c.req.raw.body !== null) {
      const media = c.req.header("content-type")?.split(";")[0]?.trim().toLowerCase();
      if (media !== "application/json") { refused.push(c.req.path); return c.json({ error: "json_required" }, 415); }
    }
    await next();
  });
  app.get("/api/v1/services/excubitor", c => c.json({ code: "excubitor", port }));
  app.get("/health", c => c.json({ service: "excubitor" }));
  app.post("/api/v1/aws-compute/jobs/:id/cancel", c => { accepted.push(c.req.path); return c.json(job, stopStatus); });
  app.post("/api/v1/revisor-builds/:id/:action", c => {
    accepted.push(c.req.path);
    return c.json({ status: "accepted", operationId: "operation-1" }, 202);
  });
  port = await new Promise<number>(ready => {
    server = serve({ fetch: app.fetch, hostname: "127.0.0.1", port: 0 }, (address: AddressInfo) => ready(address.port));
  });
  return { env: { CONCORDIA_EXCUBITOR_URL: `http://127.0.0.1:${port}` }, accepted, refused };
}

describe("Excubitor JSON gate", () => {
  it.each([200, 202] as const)("lets an AWS stop through (%i)", async status => {
    const ex = await fakeExcubitor(status);
    await expect(awsExcubitorTransport(ex.env).cancel(operation)).resolves.toMatchObject({ operation_id: operation, release: "requested" });
    expect(ex.accepted).toEqual([`/api/v1/aws-compute/jobs/${operation}/cancel`]);
    expect(ex.refused).toEqual([]);
  });

  it.each(["dispatch", "reconcile"] as const)("lets a platform build %s through", async action => {
    const ex = await fakeExcubitor();
    await expect(excubitorBuildDispatch(ex.env, fetch, action)("build-1")).resolves.toEqual({ status: "accepted", operationId: "operation-1" });
    expect(ex.accepted).toEqual([`/api/v1/revisor-builds/build-1/${action}`]);
    expect(ex.refused).toEqual([]);
  });

  it("still refuses a POST without a body", async () => {
    const ex = await fakeExcubitor();
    const response = await fetch(`${ex.env.CONCORDIA_EXCUBITOR_URL}/api/v1/aws-compute/jobs/${operation}/cancel`, { method: "POST" });
    expect(response.status).toBe(415);
    expect(ex.accepted).toEqual([]);
  });
});
