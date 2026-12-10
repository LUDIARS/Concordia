import { describe, expect, it } from "vitest";
import {
  DB_READONLY_URL_ENV,
  DB_URL_ENV,
  KVS_HMAC_KEY_ENV,
  KVS_URL_ENV,
  ProcessCredentialHolder,
} from "./process-credentials.js";

const DB_VALUE = "postgres://concordia:hidden-db@db.invalid/concordia";
const KVS_VALUE = "redis://concordia:hidden-kvs@kvs.invalid:6379";

describe("資格情報の預かり (SPEC-CC-KVS-CREDENTIALS、 db-port §17.2)", () => {
  it("入口で env から外して預かり、 子へ受け継がれる env に残さない。 名前は大文字小文字を区別しない", () => {
    const holder = new ProcessCredentialHolder();
    const live: NodeJS.ProcessEnv = { [DB_URL_ENV]: DB_VALUE, concordia_kvs_url: KVS_VALUE, [KVS_HMAC_KEY_ENV]: "  ", PATH: "x" };
    expect(holder.adopt(live).sort()).toEqual([DB_URL_ENV, KVS_URL_ENV].sort());
    expect(live).toEqual({ PATH: "x" });
    expect(holder.get(DB_URL_ENV, live, live)).toBe(DB_VALUE);
    expect(holder.get(KVS_URL_ENV, live, live)).toBe(KVS_VALUE);
    expect(holder.get(KVS_HMAC_KEY_ENV, live, live)).toBeNull();
    expect(holder.names()).toEqual([DB_URL_ENV, KVS_URL_ENV]);
  });

  it("後から live の env に置かれた値も、 読むときに外して預かる", () => {
    const holder = new ProcessCredentialHolder();
    const live: NodeJS.ProcessEnv = {};
    expect(holder.get(DB_READONLY_URL_ENV, live, live)).toBeNull();
    live[DB_READONLY_URL_ENV] = DB_VALUE;
    expect(holder.get(DB_READONLY_URL_ENV, live, live)).toBe(DB_VALUE);
    expect(live[DB_READONLY_URL_ENV]).toBeUndefined();
  });

  it("写しの env はその中だけを読み、 預かった値を混ぜず、 写しも書き換えない", () => {
    const holder = new ProcessCredentialHolder();
    const live: NodeJS.ProcessEnv = { [DB_URL_ENV]: DB_VALUE };
    holder.adopt(live);
    const copy: NodeJS.ProcessEnv = { [KVS_URL_ENV]: KVS_VALUE };
    expect(holder.get(DB_URL_ENV, copy, live)).toBeNull();
    expect(holder.get(KVS_URL_ENV, copy, live)).toBe(KVS_VALUE);
    expect(copy[KVS_URL_ENV]).toBe(KVS_VALUE);
  });

  it("値は JSON に出さない", () => {
    const holder = new ProcessCredentialHolder();
    holder.adopt({ [DB_URL_ENV]: DB_VALUE });
    expect(JSON.stringify({ holder })).not.toContain("hidden-db");
  });
});
