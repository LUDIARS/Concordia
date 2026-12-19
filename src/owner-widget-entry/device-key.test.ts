import { randomBytes } from "node:crypto";
import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import {
  evaluateDeviceKeyVerification,
  hashOwnerDeviceKey,
  normalizeDeviceKeyName,
  type OwnerDeviceKeyRecord,
} from "./device-key-domain.js";
import { OwnerDeviceKeysRepository } from "./device-key-repo.js";
import { OwnerDeviceKeysService, type ConsecutiveMismatchEvent } from "./device-key-service.js";
import {
  selectOwnerEntrySessionOptions,
  validateOwnerEntrySessionTarget,
} from "./owner-entry-policy.js";

function runtimeKey(): string {
  return randomBytes(24).toString("base64url");
}

describe("owner device key domain & service (CC-UL-INV-11/13)", () => {
  it("hashOwnerDeviceKey returns 64-char sha256 hex without plaintext", () => {
    const plain = runtimeKey();
    const hashed = hashOwnerDeviceKey(plain);
    expect(hashed).toMatch(/^[a-f0-9]{64}$/);
    expect(hashed).not.toContain(plain);
  });

  it("evaluateDeviceKeyVerification refuses when 0 active keys, missing, invalid, or revoked", () => {
    const activePlain = runtimeKey();
    const revokedPlain = runtimeKey();
    const otherPlain = runtimeKey();

    const activeRow: OwnerDeviceKeyRecord = {
      id: "odk_active",
      name: "iPhone",
      key_hash: hashOwnerDeviceKey(activePlain),
      issued_at: 1000,
      revoked_at: null,
      last_used_at: null,
    };
    const revokedRow: OwnerDeviceKeyRecord = {
      id: "odk_revoked",
      name: "Old iPhone",
      key_hash: hashOwnerDeviceKey(revokedPlain),
      issued_at: 900,
      revoked_at: 950,
      last_used_at: null,
    };

    // 0 本・失効済みのみは no_active_keys
    expect(evaluateDeviceKeyVerification(activePlain, [])).toEqual({ ok: false, reason: "no_active_keys" });
    expect(evaluateDeviceKeyVerification(revokedPlain, [revokedRow])).toEqual({ ok: false, reason: "no_active_keys" });

    // 未指定・不一致・失効済み
    expect(evaluateDeviceKeyVerification(null, [activeRow])).toEqual({ ok: false, reason: "missing" });
    expect(evaluateDeviceKeyVerification("", [activeRow])).toEqual({ ok: false, reason: "missing" });
    expect(evaluateDeviceKeyVerification(otherPlain, [activeRow])).toEqual({ ok: false, reason: "invalid" });
    expect(evaluateDeviceKeyVerification(revokedPlain, [activeRow, revokedRow])).toEqual({ ok: false, reason: "revoked" });

    // 一致時は公開ビューのみ (key_hash 無し)
    const verified = evaluateDeviceKeyVerification(activePlain, [activeRow, revokedRow]);
    expect(verified).toEqual({
      ok: true,
      key: {
        id: "odk_active",
        name: "iPhone",
        issued_at: 1000,
        revoked_at: null,
        last_used_at: null,
      },
    });
    if (verified.ok) {
      expect("key_hash" in verified.key).toBe(false);
    }
  });

  it("normalizeDeviceKeyName rejects empty and control chars", () => {
    expect(normalizeDeviceKeyName("  iPhone 16 Pro  ")).toBe("iPhone 16 Pro");
    expect(() => normalizeDeviceKeyName("")).toThrow();
    expect(() => normalizeDeviceKeyName("bad\nname")).toThrow();
  });

  it("service stores only sha256 hash, tracks last_used_at, and alerts on consecutive mismatches without plaintext", async () => {
    const db = makeTestDb();
    const repo = new OwnerDeviceKeysRepository(testDbPort(db));
    const alerts: ConsecutiveMismatchEvent[] = [];
    let tick = 10_000;
    const service = new OwnerDeviceKeysService({
      store: repo,
      now: () => {
        tick += 100;
        return tick;
      },
      consecutiveMismatchThreshold: 3,
      onConsecutiveMismatch: (event) => {
        alerts.push(event);
      },
    });

    const issued = await service.issue("iPhone 16");
    const dbRows = await repo.list();
    expect(dbRows).toHaveLength(1);
    expect(dbRows[0]!.key_hash).toBe(hashOwnerDeviceKey(issued.plaintext));
    expect(dbRows[0]!.key_hash).not.toBe(issued.plaintext);

    // 一覧は公開ビューのみ
    const listed = await service.list();
    expect(listed).toHaveLength(1);
    expect("key_hash" in (listed[0] as unknown as Record<string, unknown>)).toBe(false);

    // 連続 3 回不一致で通知フック発火
    const wrong = runtimeKey();
    await service.verify(wrong, { endpoint: "/v1/owner-entry/tasks" });
    await service.verify(wrong, { endpoint: "/v1/owner-entry/tasks" });
    expect(alerts).toHaveLength(0);
    await service.verify(wrong, { endpoint: "/v1/owner-entry/tasks" });
    expect(alerts).toEqual([{ count: 3, reason: "invalid", endpoint: "/v1/owner-entry/tasks" }]);
    expect(JSON.stringify(alerts)).not.toContain(wrong);
    expect(JSON.stringify(alerts)).not.toContain(issued.plaintext);

    // 正常認証でカウンタリセット & last_used_at 更新
    const ok = await service.verify(issued.plaintext, { endpoint: "/v1/owner-entry/tasks" });
    expect(ok.ok).toBe(true);
    if (ok.ok) {
      expect(ok.key.last_used_at).toBeGreaterThan(0);
    }

    // 失効後は 0 本扱い (no_active_keys)
    const revoked = await service.revoke(issued.key.id);
    expect(revoked.revoked_at).toBeGreaterThan(0);
    expect(await service.verify(issued.plaintext)).toEqual({ ok: false, reason: "no_active_keys" });
  });
});

describe("owner-entry session selection & target policy (CC-UL-INV-14)", () => {
  it("selectOwnerEntrySessionOptions keeps only active owner personal sessions", () => {
    const sessions = [
      { id: "s-owner-self", provider: "claude-code", repo_path: "/r/cc", branch: "main", status: "active", current_task: "実装", metadata: JSON.stringify({ launch_origin: "self" }) },
      { id: "s-owner-bare", provider: "codex-cli", repo_path: "/r/cc", branch: "main", status: "active", current_task: null, metadata: null },
      { id: "s-ended", provider: "claude-code", repo_path: "/r/cc", branch: "main", status: "ended", current_task: "終了", metadata: JSON.stringify({ launch_origin: "self" }) },
      { id: "s-sub", provider: "claude-code", repo_path: "/r/cc", branch: "main", status: "active", current_task: "子会社", metadata: JSON.stringify({ launch_origin: "self", subsidiary_id: "sub_1" }) },
      { id: "s-consult", provider: "claude-code", repo_path: "/r/cc", branch: "main", status: "active", current_task: "相談", metadata: JSON.stringify({ consult_api: { requesterId: "u1" } }) },
      { id: "s-separate", provider: "claude-code", repo_path: "/r/cc", branch: "main", status: "active", current_task: "別アカウント", metadata: JSON.stringify({ account: "separate" }) },
      { id: "s-other", provider: "claude-code", repo_path: "/r/cc", branch: "main", status: "active", current_task: "他人", metadata: JSON.stringify({ launch_origin: "other" }) },
    ] as const;

    const options = selectOwnerEntrySessionOptions(sessions, () => "Cc");
    expect(options.map((o) => o.session_id)).toEqual(["s-owner-self", "s-owner-bare"]);

    expect(validateOwnerEntrySessionTarget(null)).toEqual({ ok: false, status: 404, error: "session_not_found" });
    expect(validateOwnerEntrySessionTarget(sessions[0])).toEqual({ ok: true });
    expect(validateOwnerEntrySessionTarget(sessions[2])).toEqual({ ok: false, status: 409, error: "session_not_active" });
    expect(validateOwnerEntrySessionTarget(sessions[3])).toEqual({ ok: false, status: 403, error: "session_not_owner_personal" });
    expect(validateOwnerEntrySessionTarget(sessions[4])).toEqual({ ok: false, status: 403, error: "session_not_owner_personal" });
    expect(validateOwnerEntrySessionTarget(sessions[5])).toEqual({ ok: false, status: 403, error: "session_not_owner_personal" });
    expect(validateOwnerEntrySessionTarget(sessions[6])).toEqual({ ok: false, status: 403, error: "session_not_owner_personal" });
  });
});
