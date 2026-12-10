import { Hono } from "hono";
import { mkdir, mkdtemp, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, beforeEach, describe, expect, it } from "vitest";

import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { ADMIN_TOKEN_HEADER } from "../admin/admin-actor.js";
import { adminActorGuard } from "../api/admin-actor-guard.js";
import { privacyRouter } from "../api/privacy.js";
import { ObservationStore } from "../cloud-observation/store.js";
import { openAwsJournalDb } from "../cloud-work/aws-journal-db.js";
import { openColabJournalDb } from "../cloud-work/colab-journal-db.js";
import { PersonalDataRepo } from "../db/personal-data-repo.js";
import { openGlabUnityHubDb } from "../glab-unity-hub/adapters/hub-db.js";
import { notCoveredStores } from "./not-covered.js";
import { DEFAULT_RETENTION_POLICY } from "./policy.js";
import { createSideStorePersonalData, isCernereUserId } from "./side-store-personal-data.js";
import { sideStoreLocations } from "./side-store-retention.js";

// 架空の ID と管理トークン。 保管庫は毎回作る一時ディレクトリに置く。
const ALICE = "100000000000000001";
const OWNER = "0f8fad5b-d9cb-469f-a165-70867728950e";
const TOKEN = "test-admin-token";

let root: string;
beforeEach(async () => { root = await mkdtemp(join(tmpdir(), "cc-side-store-privacy-")); });
afterEach(async () => { await rm(root, { recursive: true, force: true }); });

function locations() {
  return sideStoreLocations({ cloudWorkRoot: join(root, "cloud-work"), observationRoot: join(root, "artifacts"), glabDbPath: join(root, "glab", "hub.sqlite") });
}

async function seed(): Promise<void> {
  const loc = locations();
  await mkdir(loc.observationRoot!, { recursive: true });
  const observations = await ObservationStore.open(loc.observationRoot!);
  await observations.receive("tokyo", "run", { id: "q", sequence: 1, kind: "question", questionId: "height", message: "How tall?" }, 1000);
  await observations.answer("tokyo", "run", "height", "10 floors", ALICE, 2000);
  await observations.close();

  const glab = await openGlabUnityHubDb(loc.glabDbPath!);
  await glab.exec(`INSERT INTO glab_unity_tokens (id, token_hash, display_prefix, discord_user_id, guild_id, created_at, expires_at)
    VALUES ('t', 'h', 'glab_x', ?, 'g', '2026-01-01T00:00:00.000Z', '2026-02-01T00:00:00.000Z')`, [ALICE]);
  await glab.close();

  const payload = (id: string, extra: Record<string, unknown>) => JSON.stringify({
    attemptId: id, taskReference: "task", targetId: "target", sessionId: "s", owner: { userId: OWNER, organizationId: "org" }, ...extra,
  });
  const aws = await openAwsJournalDb(loc.awsJournalPath!);
  await aws.exec(`INSERT INTO aws_runs (id, scope, target, fingerprint, created_at, active, payload, released_at)
    VALUES ('done', 's', 't1', 'f1', 1, 0, ?, 5), ('running', 's', 't2', 'f2', 1, 1, ?, NULL)`,
  [payload("done", { job: { release: "confirmed" } }), payload("running", {})]);
  await aws.close();

  const colab = await openColabJournalDb(loc.colabRoot!);
  await colab.exec(`INSERT INTO runs (id, fingerprint, owner_scope, payload, active, lease_owner, lease_until, created_at, released_at)
    VALUES ('c', 'f', 'org:x', ?, 0, '', 0, 1, 5)`, [JSON.stringify({
    attemptId: "c", taskReference: "task", targetId: "target", binding: { ownerId: OWNER, organizationId: "org" }, resourceRelease: "released",
  })]);
  await colab.close();
}

function makeApp() {
  const db = makeTestDb();
  const app = new Hono().route("/v1/privacy", privacyRouter({
    repo: new PersonalDataRepo(testDbPort(db), { requesterHmacs: () => [] }),
    authorize: adminActorGuard(TOKEN),
    notCovered: () => notCoveredStores(DEFAULT_RETENTION_POLICY, 7),
    policyViolationBlockDays: () => 365,
    sideStores: createSideStorePersonalData(locations()),
  }));
  return (path: string, init: RequestInit = {}) => {
    const headers = new Headers(init.headers);
    headers.set(ADMIN_TOKEN_HEADER, TOKEN);
    return app.request(path, { ...init, headers });
  };
}

const erase = (confirm: string): RequestInit => ({
  method: "DELETE", headers: { "content-type": "application/json" }, body: JSON.stringify({ confirm }),
});

describe("/v1/privacy over the side stores", () => {
  it("exports and erases a Discord user's observation answers and GLab tokens", async () => {
    await seed();
    const request = makeApp();
    const exported = await (await request(`/v1/privacy/people/discord/${ALICE}`)).json() as { stores: Record<string, unknown[]>; incomplete: string[] };
    expect(exported.stores.cloud_observation_answers).toMatchObject([{ attempt: "run", answer: "10 floors" }]);
    expect(exported.stores.glab_unity_tokens).toHaveLength(1);
    expect(exported.incomplete).toEqual([]);

    const res = await request(`/v1/privacy/people/discord/${ALICE}`, erase(ALICE));
    expect(res.status).toBe(200);
    const body = await res.json() as { counts: Record<string, number>; incomplete: string[] };
    expect(body.counts).toMatchObject({ cloud_observation_answers: 1, glab_unity_tokens: 1 });
    expect(body.incomplete).toEqual([]);
    const again = await (await request(`/v1/privacy/people/discord/${ALICE}`)).json() as { stores: Record<string, unknown[]> };
    expect(again.stores.cloud_observation_answers).toEqual([]);
    expect(again.stores.glab_unity_tokens).toEqual([]);
  });

  it("erases a Cernere requester from released cloud runs and reports the running one as retained", async () => {
    await seed();
    const request = makeApp();
    const exported = await (await request(`/v1/privacy/people/cernere/${OWNER}`)).json() as { stores: Record<string, unknown[]> };
    expect(exported.stores.cloud_aws_runs).toHaveLength(2);
    expect(exported.stores.cloud_colab_runs).toHaveLength(1);
    expect(exported.stores.chat_messages).toBeUndefined();

    const body = await (await request(`/v1/privacy/people/cernere/${OWNER}`, erase(OWNER))).json() as {
      counts: Record<string, number>; retained: Array<{ store: string; reason_kind: string; expires_at: string | null }>;
    };
    expect(body.counts).toEqual({ cloud_aws_runs: 1, cloud_colab_runs: 1 });
    expect(body.retained).toEqual([expect.objectContaining({ store: "cloud_aws_runs", reason_kind: "unreleased_cloud_run", expires_at: null })]);
    expect((await request("/v1/privacy/people/cernere/bad%20id")).status).toBe(400);
  });

  it("returns empty results without creating files when the side stores do not exist", async () => {
    const side = createSideStorePersonalData(locations());
    expect(await side.exportPerson("discord", ALICE)).toEqual({
      stores: { cloud_observation_answers: [], glab_unity_tokens: [], glab_unity_audit: [], glab_unity_spec_drafts: [] }, incomplete: [],
    });
    expect(await side.erasePerson("cernere", OWNER)).toEqual({ counts: { cloud_aws_runs: 0, cloud_colab_runs: 0 }, retained: [], incomplete: [] });
  });

  it("lists a side store that cannot be opened as incomplete", async () => {
    const loc = locations();
    await mkdir(join(root, "glab"), { recursive: true });
    await writeFile(loc.glabDbPath!, "not a database file at all, just text that is long enough to be read as a header");
    const side = createSideStorePersonalData(loc);
    expect((await side.erasePerson("discord", ALICE)).incomplete).toEqual(["glab_unity_tokens", "glab_unity_audit", "glab_unity_spec_drafts"]);
  });

  it("accepts only plain Cernere user ids", () => {
    expect(isCernereUserId(OWNER)).toBe(true);
    expect(isCernereUserId("a%")).toBe(false);
    expect(isCernereUserId("")).toBe(false);
  });
});
