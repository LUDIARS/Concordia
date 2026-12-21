import { describe, expect, it } from "vitest";
import type { SessionRow } from "../../shared/types.js";
import {
  generateSessionSecret,
  OWNER_STAMP_VERIFIED_METADATA_KEY,
  SESSION_SECRET_HASH_METADATA_KEY,
} from "../../personal-contract/session-secret.js";
import { PatchSchema, serializeSession, StartSchema, toSpawnProvider } from "./shared.js";

function session(overrides: Partial<SessionRow> = {}): SessionRow {
  return {
    id: "s1",
    provider: "codex-cli",
    repo_path: "E:/Document/Ars",
    repo_origin: "https://github.com/LUDIARS/Concordia",
    branch: "feat/x",
    host: "host",
    started_at: 1,
    ended_at: null,
    status: "active",
    last_seen_at: 2,
    current_task: null,
    transcript_path: null,
    metadata: null,
    ws_clients: 0,
    target_project: null,
    ...overrides,
  };
}

describe("antigravity-cli (Lictor の agy provider)", () => {
  it("session 登録で受理し、 spawn 時は lictor agy に写す", () => {
    expect(toSpawnProvider("antigravity-cli")).toBe("agy");
    expect(toSpawnProvider("gemini-cli")).toBe("gemini");
    const parsed = StartSchema.safeParse({
      id: "lictor-agy-1", provider: "antigravity-cli", repo_path: "E:/Document/Ars/Concordia", host: "host",
    });
    expect(parsed.success).toBe(true);
  });
});

it("accepts Grok CLI registration and resolves spawn to lictor grok", () => {
  expect(StartSchema.safeParse({ id: "lictor-grok-1", provider: "grok-cli", repo_path: "E:/fixture", host: "host" }).success)
    .toBe(true);
  expect(toSpawnProvider("grok-cli")).toBe("grok");
});

describe("serializeSession", () => {
  it("includes target_project", () => {
    expect(serializeSession(session({ target_project: "E:/Document/Ars/Lictor" }))).toMatchObject({
      target_project: "E:/Document/Ars/Lictor",
    });
    expect(serializeSession(session({ target_project: null }))).toMatchObject({
      target_project: null,
    });
  });

  it("exposes progress and work phase as one JSON document", () => {
    const view = serializeSession(session({
      metadata: JSON.stringify({
        desktop_plan: {
          phase: "working",
          steps: [{ content: "調べる", status: "in_progress" }],
          summary: null,
          updated_at: 5,
        },
      }),
    }));
    expect(view.progress_status).toMatchObject({
      kind: "progress_status",
      plan: { status: "作業中 (1/1): 調べる", steps: [{ content: "調べる", status: "in_progress" }] },
      work_phase: { phase: "unknown", label: "未確認" },
    });
  });
});

describe("PatchSchema", () => {
  it("accepts a transcript_path update or clearing it", () => {
    expect(PatchSchema.parse({ transcript_path: "/provider/sessions/a.jsonl" }))
      .toMatchObject({ transcript_path: "/provider/sessions/a.jsonl" });
    expect(PatchSchema.parse({ transcript_path: null }))
      .toMatchObject({ transcript_path: null });
  });

  it("rejects external writes to protected session_secret_hash and owner_stamp_verified metadata keys", () => {
    const generated = generateSessionSecret();
    expect(StartSchema.safeParse({
      id: "lictor-1",
      provider: "claude-code",
      repo_path: "E:/Document/Ars/Concordia",
      host: "host",
      metadata: { [SESSION_SECRET_HASH_METADATA_KEY]: generated.hash },
    }).success).toBe(false);
    expect(StartSchema.safeParse({
      id: "lictor-1",
      provider: "claude-code",
      repo_path: "E:/Document/Ars/Concordia",
      host: "host",
      metadata: { [OWNER_STAMP_VERIFIED_METADATA_KEY]: true },
    }).success).toBe(false);
    expect(PatchSchema.safeParse({
      metadata: { [SESSION_SECRET_HASH_METADATA_KEY]: generated.hash },
    }).success).toBe(false);
    expect(PatchSchema.safeParse({
      metadata: { [OWNER_STAMP_VERIFIED_METADATA_KEY]: true },
    }).success).toBe(false);
  });

  it("strips session_secret_hash from serializeSession while keeping owner_stamp_verified", () => {
    const generated = generateSessionSecret();
    const view = serializeSession(session({
      metadata: JSON.stringify({
        launch_origin: "self",
        [OWNER_STAMP_VERIFIED_METADATA_KEY]: true,
        [SESSION_SECRET_HASH_METADATA_KEY]: generated.hash,
      }),
    }));
    expect(view.metadata).toEqual({
      launch_origin: "self",
      [OWNER_STAMP_VERIFIED_METADATA_KEY]: true,
    });
    expect(JSON.stringify(view)).not.toContain(generated.hash);
  });
});
