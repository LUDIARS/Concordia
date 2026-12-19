import { existsSync, readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";
import {
  boundEnvNames,
  CREDENTIAL_DISTRIBUTION,
  credentialGrant,
  requireCredentialGrant,
  type CredentialGrant,
} from "./credential-distribution.js";
import { SIDE_STORES } from "./side-store/side-stores.js";

const ROOT = new URL("../../", import.meta.url);
const read = (path: string): string => readFileSync(new URL(path, ROOT), "utf8");

function catalogConcordiaCodes(): string[] {
  return [...read("excubitor.catalog.yaml").matchAll(/^\s*- code:\s*(concordia[a-z0-9-]*)\s*$/gm)].map((match) => match[1]!);
}

describe("資格情報の配り先 (SPEC-CC-KVS-CREDENTIALS、 db-port §17.2)", () => {
  it("catalog の Concordia のサービスと、 別の保管庫を開くプロセスを漏れなく含む", () => {
    const codes = CREDENTIAL_DISTRIBUTION.map((grant) => grant.code);
    expect(new Set(codes).size).toBe(codes.length);
    const catalog = catalogConcordiaCodes();
    expect(catalog.length).toBeGreaterThan(0);
    for (const code of catalog) expect(credentialGrant(code)?.inCatalog, code).toBe(true);
    for (const grant of CREDENTIAL_DISTRIBUTION) expect(catalog.includes(grant.code), grant.code).toBe(grant.inCatalog);
    for (const store of SIDE_STORES) {
      for (const process of store.processes) {
        const grant = credentialGrant(process.code);
        expect(grant, `${store.name}:${process.code}`).not.toBeNull();
        if (process.access === "write") expect(grant!.database, process.code).toBe("write");
      }
    }
  });

  it("どの入口も資格情報を env から外し、 KVS を使うプロセスは自分の code で KVS を開く", () => {
    for (const grant of CREDENTIAL_DISTRIBUTION) {
      expect(existsSync(new URL(grant.entry, ROOT)), grant.entry).toBe(true);
      const source = read(grant.entry);
      // src/server.ts は bootstrap/core.ts を経由する。
      const body = grant.entry === "src/server.ts" ? `${source}\n${read("src/bootstrap/core.ts")}` : source;
      expect(body, grant.entry).toContain("adoptProcessCredentials(process.env)");
      if (grant.widgetCallerToken) expect(body, grant.entry).toContain("takeWidgetCallerTokenFromEnv(");
      if (grant.kvs) expect(body, grant.entry).toContain(`startProcessKvs({ code: "${grant.code}"`);
      else expect(body, grant.entry).not.toContain("startProcessKvs(");
    }
  });

  it("要るものだけを紐付ける。 HMAC の鍵は相談の受付をする本体だけ。 中継を受けるのは本体だけ。 ウィジェット呼び出し元トークンは本体とブリッジだけ", () => {
    expect(boundEnvNames(requireCredentialGrant("concordia"))).toEqual([
      "CONCORDIA_DB_BACKEND", "CONCORDIA_DATABASE_URL", "CONCORDIA_KVS", "CONCORDIA_KVS_URL", "CONCORDIA_KVS_HMAC_KEY", "CONCORDIA_WIDGET_CALLER_TOKEN",
    ]);
    expect(boundEnvNames(requireCredentialGrant("concordia-widget-bridge"))).toEqual(["CONCORDIA_WIDGET_CALLER_TOKEN"]);
    expect(boundEnvNames(requireCredentialGrant("concordia-cloud-artifact"))).toEqual(["CONCORDIA_DB_BACKEND", "CONCORDIA_DATABASE_URL"]);
    expect(CREDENTIAL_DISTRIBUTION.filter((grant) => grant.kvsHmacKey).map((grant) => grant.code)).toEqual(["concordia"]);
    expect(CREDENTIAL_DISTRIBUTION.filter((grant) => grant.widgetCallerToken).map((grant) => grant.code)).toEqual([
      "concordia", "concordia-widget-bridge",
    ]);
    expect(CREDENTIAL_DISTRIBUTION.filter((grant) => grant.eventRelay === "subscribe").map((grant) => grant.code)).toEqual(["concordia"]);
    expect(CREDENTIAL_DISTRIBUTION.filter((grant) => grant.sessionPresence).map((grant) => grant.code)).toEqual(["concordia"]);
    for (const grant of CREDENTIAL_DISTRIBUTION) {
      if (!grant.kvs) {
        expect([grant.kvsHmacKey, grant.eventRelay, grant.codexRateCache, grant.sessionPresence], grant.code).toEqual([false, "none", false, false]);
      }
    }
  });

  it("読むだけのプロセスには読み取り専用の URL だけを紐付ける", () => {
    const reader: CredentialGrant = { ...requireCredentialGrant("concordia-control"), code: "reader", database: "read" };
    expect(boundEnvNames(reader)).toEqual(["CONCORDIA_DB_BACKEND", "CONCORDIA_DATABASE_READONLY_URL"]);
    expect(boundEnvNames({ ...reader, database: "none" })).toEqual([]);
  });

  it("表に無い code は止める", () => {
    expect(credentialGrant("concordia-unknown")).toBeNull();
    expect(() => requireCredentialGrant("concordia-unknown")).toThrow(TypeError);
  });
});
