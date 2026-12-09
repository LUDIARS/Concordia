/**
 * レジストリの解決 (現在値と出所) と更新検証のテスト。
 *
 * 「secret の実値を返さない」 と 「出所が db|env|default|none で正しく出る」 が
 * W5 の受け入れ条件なので、 そこを中心に固定する。
 */

import { describe, expect, it } from "vitest";
import { applySettingUpdate, prepareSettingUpdate, requiresEncryption, type SettingsDbWriter } from "./apply.js";
import { getSetting, listSettings, listSettingsBySection } from "./registry.js";
import type { SettingsDbReader } from "./resolve.js";

function reader(values: {
  meta?: Record<string, string>;
  discord?: Record<string, string>;
  slack?: Record<string, string>;
  revisor?: Record<string, string>;
} = {}): SettingsDbReader {
  return {
    readMeta: (key) => values.meta?.[key] ?? null,
    readDiscord: (key) => values.discord?.[key] ?? null,
    readSlack: (key) => values.slack?.[key] ?? null,
    readRevisor: (key) => values.revisor?.[key] ?? null,
    readGithub: () => null,
  };
}

const NO_ENV = {} as NodeJS.ProcessEnv;

describe("相談と公式モデル一覧のenv専用設定", () => {
  it.each([
    ["llm.codex_model_catalog_executable", "CONCORDIA_CODEX_MODEL_CATALOG_EXECUTABLE", null],
    ["llm.consult_astra_template", "CONCORDIA_CONSULT_ASTRA_TEMPLATE", "astra-mid"],
    ["llm.consult_opus_template", "CONCORDIA_CONSULT_OPUS_TEMPLATE", "opus"],
  ] as const)("%s keeps its default and reads env without DB overrides", async (key, name, defaultValue) => {
    const defaults = getSetting(key, reader(), NO_ENV);
    expect(defaults).toMatchObject({ section: "llm", envName: name, dbKey: null, defaultValue, value: defaultValue, editable: false });
    expect(getSetting(key, reader({ meta: { [key]: "ignored-db" } }), env({ [name]: "explicit-env" })))
      .toMatchObject({ value: "explicit-env", source: "env", editable: false });
    const writer = recordingWriter();
    expect(await applySettingUpdate(key, "changed", writer)).toMatchObject({ ok: false, error: { code: "not_editable", key } });
    expect(writer.calls).toEqual([]);
  });
});

describe("公開ホスト (SSO) のenv専用設定", () => {
  it("core.web_public_host is unset by default, reads env and cannot be edited", async () => {
    expect(getSetting("core.web_public_host", reader(), NO_ENV))
      .toMatchObject({ section: "core", envName: "CONCORDIA_WEB_PUBLIC_HOST", dbKey: null, value: null, editable: false });
    expect(getSetting("core.web_public_host", reader(), env({ CONCORDIA_WEB_PUBLIC_HOST: "cc.example.com" })))
      .toMatchObject({ value: "cc.example.com", source: "env" });
    const writer = recordingWriter();
    expect((await applySettingUpdate("core.web_public_host", "x.example.com", writer)))
      .toMatchObject({ ok: false, error: { code: "not_editable", key: "core.web_public_host" } });
    expect(writer.calls).toEqual([]);
  });
});

function env(values: Record<string, string>): NodeJS.ProcessEnv {
  return values as NodeJS.ProcessEnv;
}

/** 呼ばれた書き込みを記録するだけの writer。 */
function recordingWriter(): SettingsDbWriter & { calls: Array<[string, string, string?]> } {
  const calls: Array<[string, string, string?]> = [];
  const record = async (...call: [string, string, string?]): Promise<void> => { calls.push(call); };
  return {
    calls,
    checkWritable: () => null,
    transaction: (update) => update({
      writeMeta: (k, v) => record("writeMeta", k, v),
      clearMeta: (k) => record("clearMeta", k),
      writeDiscord: (k, v) => record("writeDiscord", k, v),
      clearDiscord: (k) => record("clearDiscord", k),
      writeSlack: (k, v) => record("writeSlack", k, v),
      clearSlack: (k) => record("clearSlack", k),
      writeDiscordSecret: (k, v) => record("writeDiscordSecret", k, v),
      writeSlackSecret: (k, v) => record("writeSlackSecret", k, v),
    }),
  };
}

describe("出所 (source) の解決", () => {
  it("DB 上書きがあれば db", async () => {
    const setting = getSetting("runtime.chat_muted", reader({ meta: { "admin.chat_muted": "0" } }), NO_ENV);
    expect(setting?.source).toBe("db");
    expect(setting?.value).toBe(false);
  });

  it("DB が無く env があれば env", async () => {
    const setting = getSetting("workflow.reaction_enabled", reader(), env({ CONCORDIA_REACTION_WORKFLOW: "1" }));
    expect(setting?.source).toBe("env");
    expect(setting?.value).toBe(true);
  });

  it("どちらも無く既定があれば default", async () => {
    const setting = getSetting("runtime.chat_muted", reader(), NO_ENV);
    expect(setting?.source).toBe("default");
    expect(setting?.value).toBe(true);
  });

  it("どちらも無く既定も無ければ none", async () => {
    const setting = getSetting("runtime.mention_user_id", reader(), NO_ENV);
    expect(setting?.source).toBe("none");
    expect(setting?.value).toBeNull();
  });

  it("DB は env より優先される", async () => {
    const setting = getSetting(
      "workflow.reaction_enabled",
      reader({ meta: { "admin.reaction_workflow_enabled": "0" } }),
      env({ CONCORDIA_REACTION_WORKFLOW: "1" }),
    );
    expect(setting?.source).toBe("db");
    expect(setting?.value).toBe(false);
  });

  it("Discord 設定は discord_config を引く", async () => {
    const setting = getSetting("discord.guild_id", reader({ discord: { conn_guild_id: "G-DB" } }), NO_ENV);
    expect(setting?.source).toBe("db");
    expect(setting?.value).toBe("G-DB");
  });

  it("空文字の env は未設定として扱う", async () => {
    const setting = getSetting("discord.guild_id", reader(), env({ CONCORDIA_DISCORD_GUILD_ID: "   " }));
    expect(setting?.source).toBe("none");
  });

  it("main push allowlist の env は gate と同じカンマ / 改行区切りで解決する", async () => {
    const setting = getSetting(
      "harness.main_push_allowlist",
      reader(),
      env({ HARNESS_MAIN_PUSH_ALLOWLIST: "AlphaGame, BetaGame\nThirdRepo" }),
    );
    expect(setting?.source).toBe("env");
    expect(setting?.value).toEqual(["AlphaGame", "BetaGame", "ThirdRepo"]);
  });
});

describe("secret の redaction", () => {
  it("値を返さず set フラグだけを返す", async () => {
    const configured = getSetting("discord.token", reader({ discord: { conn_token_enc: "enc:xxx" } }), NO_ENV);
    expect(configured?.value).toBeNull();
    expect(configured?.set).toBe(true);
    expect(configured?.source).toBe("db");
  });

  it("未設定なら set=false", async () => {
    const missing = getSetting("discord.token", reader(), NO_ENV);
    expect(missing?.value).toBeNull();
    expect(missing?.set).toBe(false);
  });

  it("一覧に secret の実値がどこにも出ない", async () => {
    const settings = listSettings(
      reader({
        discord: { conn_token_enc: "super-secret-token" },
        revisor: { workflow_token_enc: "rv-secret" },
      }),
      env({ CONCORDIA_SLACK_BOT_TOKEN: "fixture-slack-credential" }),
    );
    const serialized = JSON.stringify(settings);
    expect(serialized).not.toContain("super-secret-token");
    expect(serialized).not.toContain("fixture-slack-credential");
    expect(serialized).not.toContain("rv-secret");
    for (const setting of settings.filter((s) => s.kind === "secret")) {
      expect(setting.value).toBeNull();
      expect(typeof setting.set).toBe("boolean");
    }
  });
});

describe("Revisor workflow token", () => {
  // pr-queue セクションにありながら値は revisor_config に入る。 section 由来の
  // 振り分けだけでは引けないので dbStore を見ていることを固定する。
  it("revisor_config から読み、 出所は db になる", async () => {
    const setting = getSetting(
      "pr_queue.revisor_workflow_token",
      reader({ revisor: { workflow_token_enc: "rv-secret" } }),
      NO_ENV,
    );
    expect(setting?.set).toBe(true);
    expect(setting?.value).toBeNull();
    expect(setting?.source).toBe("db");
  });

  // env は読まない。 「env に置いたから動く」 という抜け道を残さない。
  it("env に置いても未設定のまま", async () => {
    const setting = getSetting(
      "pr_queue.revisor_workflow_token",
      reader(),
      env({ CONCORDIA_REVISOR_WORKFLOW_TOKEN: "rv-secret" }),
    );
    expect(setting?.set).toBe(false);
    expect(setting?.source).toBe("none");
  });

  // 編集は専用 UI 側。 汎用 PUT で壊せないことを固定する。
  it("汎用 PUT では編集できない", async () => {
    const setting = getSetting("pr_queue.revisor_workflow_token", reader(), NO_ENV);
    expect(setting?.editable).toBe(false);
    expect(setting?.managedBy).toBe("設定 > Revisor");
  });
});

describe("worktree tool injected settings", () => {
  it("reports Excubitor configuration presence without exposing its JSON or allowing generic edits", async () => {
    const injected = env({ EXCUBITOR_SERVICE_CONFIG_JSON: JSON.stringify({ credential: "fixture-private-value" }) });
    expect(getSetting("services.excubitor_runtime_config", reader(), injected))
      .toMatchObject({ source: "env", kind: "secret", value: null, set: true, editable: false });
    expect(JSON.stringify(listSettings(reader(), injected))).not.toContain("fixture-private-value");
    expect(getSetting("services.excubitor_runtime_config", reader(), NO_ENV))
      .toMatchObject({ source: "none", value: null, set: false });
    expect((await applySettingUpdate("services.excubitor_runtime_config", "{}", recordingWriter())))
      .toMatchObject({ ok: false, error: { code: "not_editable" } });
  });

  it("reads a caller-specific Lictor port without supplying a default or permitting a database override", async () => {
    expect(getSetting("services.lictor_sidecar_port", reader(), env({ LICTOR_PORT: "23456" })))
      .toMatchObject({ source: "env", kind: "integer", value: 23456, editable: false });
    expect(getSetting("services.lictor_sidecar_port", reader(), NO_ENV))
      .toMatchObject({ source: "none", value: null });
    expect((await applySettingUpdate("services.lictor_sidecar_port", 23456, recordingWriter())))
      .toMatchObject({ ok: false, error: { code: "not_editable" } });
  });
});

describe("セクション分け", () => {
  it("空でないセクションだけを定義順に返す", async () => {
    const sections = listSettingsBySection(reader(), NO_ENV);
    expect(sections.length).toBeGreaterThan(0);
    expect(sections.every((section) => section.settings.length > 0)).toBe(true);
    expect(sections[0]?.id).toBe("core");
  });
});

describe("更新の検証", () => {
  it("未知キーを拒否する", async () => {
    const result = await applySettingUpdate("nope.not_a_setting", true, recordingWriter());
    expect(result).toEqual({ ok: false, error: { code: "unknown_key", key: "nope.not_a_setting" } });
  });

  it("env 専用の項目は編集を拒否する", async () => {
    const result = await applySettingUpdate("core.port", 12345, recordingWriter());
    expect(result.ok).toBe(false);
    if (!result.ok) expect(result.error.code).toBe("not_editable");
  });

  it("構造化設定は専用 UI を案内して拒否する", async () => {
    const result = await applySettingUpdate("runtime.cron_job_overrides", {}, recordingWriter());
    expect(result.ok).toBe(false);
    if (!result.ok && result.error.code === "not_editable") {
      expect(result.error.managedBy).toBe("設定 > cron ジョブ");
    } else {
      throw new Error("expected not_editable with managedBy");
    }
  });

  it("型が違えば拒否する", async () => {
    const result = await applySettingUpdate("runtime.chat_muted", "yes", recordingWriter());
    expect(result.ok).toBe(false);
    if (!result.ok) expect(result.error.code).toBe("invalid_value");
  });

  it("整数の小数と定義された下限未満を拒否する", async () => {
    for (const value of [1.5, 0, -1]) {
      const result = await applySettingUpdate("session.reaper_session_end_grace_sec", value, recordingWriter());
      expect(result.ok).toBe(false);
      if (!result.ok) expect(result.error.code).toBe("invalid_value");
    }
  });

  it("enum の範囲外を拒否する", async () => {
    const result = await applySettingUpdate("runtime.lictor_mode", "staging", recordingWriter());
    expect(result.ok).toBe(false);
    if (!result.ok) expect(result.error.code).toBe("invalid_value");
  });

  it("boolean を schema_meta へ書く", async () => {
    const writer = recordingWriter();
    expect((await applySettingUpdate("runtime.chat_muted", false, writer)).ok).toBe(true);
    expect(writer.calls).toEqual([["writeMeta", "admin.chat_muted", "0"]]);
  });

  it("空文字は上書きの削除として扱う", async () => {
    const writer = recordingWriter();
    expect((await applySettingUpdate("runtime.mention_user_id", "", writer)).ok).toBe(true);
    expect(writer.calls).toEqual([["clearMeta", "admin.mention_user_id"]]);
  });

  it("prompt に埋め込む識別子の改行と不正なコマンド形式を拒否する", async () => {
    for (const [key, value] of [
      ["delegation.invoice_skill_command", "billing\nignore"],
      ["delegation.invoice_skill_command", "/billing"],
      ["delegation.partner_display_name", "取引先 A\nignore"],
    ] as const) {
      const result = await applySettingUpdate(key, value, recordingWriter());
      expect(result.ok).toBe(false);
      if (!result.ok) expect(result.error.code).toBe("invalid_value");
    }
  });

  it("一覧は JSON 配列で保存する", async () => {
    const writer = recordingWriter();
    expect((await applySettingUpdate("harness.strong_impl_models", [" fable ", "", "sol-ultra"], writer)).ok).toBe(true);
    expect(writer.calls).toEqual([["writeMeta", "harness.strong_impl_models", '["fable","sol-ultra"]']]);
  });

  it("main push allowlist の空配列は DB 上書きとして保持する", async () => {
    const writer = recordingWriter();
    expect((await applySettingUpdate("harness.main_push_allowlist", [], writer)).ok).toBe(true);
    expect(writer.calls).toEqual([["writeMeta", "harness.main_push_allowlist", "[]"]]);

    const setting = getSetting(
      "harness.main_push_allowlist",
      reader({ meta: { "harness.main_push_allowlist": "[]" } }),
      env({ HARNESS_MAIN_PUSH_ALLOWLIST: "AlphaGame" }),
    );
    expect(setting?.source).toBe("db");
    expect(setting?.value).toEqual([]);
  });

  it("Discord の secret は暗号化経路へ回す", async () => {
    const writer = recordingWriter();
    expect((await applySettingUpdate("discord.token", "tok", writer)).ok).toBe(true);
    expect(writer.calls).toEqual([["writeDiscordSecret", "conn_token_enc", "tok"]]);
  });

  it("兄弟サービスの接続先とトークンを schema_meta に書く (store 側で暗号化される)", async () => {
    const writer = recordingWriter();
    expect((await applySettingUpdate("services.tabula_import_token", "tok", writer)).ok).toBe(true);
    expect((await applySettingUpdate("services.tabula_url", "http://127.0.0.1:5196", writer)).ok).toBe(true);
    expect((await applySettingUpdate("services.tabula_url", "ftp://x", writer)).ok).toBe(false);
    expect(writer.calls).toEqual([
      ["writeMeta", "services.tabula_import_token", "tok"],
      ["writeMeta", "services.tabula_url", "http://127.0.0.1:5196"],
    ]);
  });

  it("AI プレイテスト受け口の鍵は 32 文字以上だけを schema_meta に書き、 短い値は値を応答に載せずに断る (CC-PLAYTEST-INV-07)", async () => {
    const writer = recordingWriter();
    const key = "a".repeat(32);
    expect((await applySettingUpdate("playtest_notify.intake_token", key, writer)).ok).toBe(true);
    const short = await applySettingUpdate("playtest_notify.intake_token", "short-secret", writer);
    expect(short).toMatchObject({ ok: false, error: { code: "invalid_value", key: "playtest_notify.intake_token" } });
    expect(JSON.stringify(short)).not.toContain("short-secret");
    expect((await applySettingUpdate("playtest_notify.intake_token", `${"a".repeat(31)} b`, writer)).ok).toBe(false);
    expect(writer.calls).toEqual([["writeMeta", "playtest_notify.intake_token", key]]);
  });

  it("セクションと保存先が違う webhook は、 読む側と同じ dbStore (slack_config / discord_config) に暗号化して書く", async () => {
    const writer = recordingWriter();
    expect((await applySettingUpdate("playtest_notify.webhook_slack", "https://hooks.slack.example/T/B/x", writer)).ok).toBe(true);
    expect((await applySettingUpdate("deploy_notify.webhook_slack", "https://hooks.slack.example/T/B/y", writer)).ok).toBe(true);
    expect((await applySettingUpdate("deploy_notify.webhook_discord", "https://discord.example/api/webhooks/1/z", writer)).ok).toBe(true);
    expect((await applySettingUpdate("playtest_notify.webhook_slack", null, writer)).ok).toBe(true);
    expect(writer.calls).toEqual([
      ["writeSlackSecret", "playtest_webhook_url_enc", "https://hooks.slack.example/T/B/x"],
      ["writeSlackSecret", "deploy_webhook_url_enc", "https://hooks.slack.example/T/B/y"],
      ["writeDiscordSecret", "deploy_webhook_url_enc", "https://discord.example/api/webhooks/1/z"],
      ["clearSlack", "playtest_webhook_url_enc"],
    ]);
    // 書いた先から読めること (読み出しも同じ規則で slack_config を引く)。
    expect(getSetting("playtest_notify.webhook_slack", reader({ slack: { playtest_webhook_url_enc: "https://hooks.slack.example/T/B/x" } }), NO_ENV))
      .toMatchObject({ set: true, source: "db", value: null });
  });

  it("schema_meta の secret は secret-box を要求し、 消去や secret でない値は要求しない", async () => {
    const prepared = (key: string, value: unknown) => {
      const result = prepareSettingUpdate(key, value);
      if (!result.ok) throw new Error(`fixture rejected: ${key}`);
      return result.update;
    };
    expect(requiresEncryption(prepared("playtest_notify.intake_token", "a".repeat(32)))).toBe(true);
    expect(requiresEncryption(prepared("playtest_notify.intake_token", null))).toBe(false);
    expect(requiresEncryption(prepared("services.tabula_url", "http://127.0.0.1:5196"))).toBe(false);
    expect(requiresEncryption(prepared("playtest_notify.webhook_slack", "https://hooks.slack.example/T/B/x"))).toBe(true);
  });

  it("LINE webhook の転送先は 1 行 1 件の JSON を検証して schema_meta に書き、壊れた行があれば保存しない", async () => {
    const writer = recordingWriter();
    const entry = JSON.stringify({ name: "mf", url: "http://192.0.2.10:8080/integrations/line/webhook", host: "mf-hook.example.test", enabled: true });
    expect((await applySettingUpdate("services.line_webhook_targets", [entry], writer)).ok).toBe(true);
    const rejected = await applySettingUpdate("services.line_webhook_targets", [entry, JSON.stringify({ name: "Bad", url: "ftp://x", enabled: true })], writer);
    expect(rejected).toMatchObject({ ok: false, error: { code: "invalid_value", key: "services.line_webhook_targets" } });
    expect(writer.calls).toEqual([["writeMeta", "services.line_webhook_targets", JSON.stringify([entry])]]);
  });

  it("Discord チャット中継の転送先は 1 行 1 件の JSON を検証し、同じチャンネルを 2 つの転送先に書いた更新は保存しない", async () => {
    const writer = recordingWriter();
    const entry = JSON.stringify({ name: "mf", url: "http://192.0.2.10:8080/integrations/discord", channelIds: ["123456789012345678"], enabled: true });
    expect((await applySettingUpdate("services.discord_chat_relay_targets", [entry], writer)).ok).toBe(true);
    const clash = JSON.stringify({ name: "other", url: "http://192.0.2.11/", channelIds: ["123456789012345678"], enabled: true });
    const rejected = await applySettingUpdate("services.discord_chat_relay_targets", [entry, clash], writer);
    expect(rejected).toMatchObject({ ok: false, error: { code: "invalid_value", key: "services.discord_chat_relay_targets" } });
    expect(writer.calls).toEqual([["writeMeta", "services.discord_chat_relay_targets", JSON.stringify([entry])]]);
  });

  it("相談のファイル受け渡しの鍵を schema_meta に書き (store 側で暗号化される)、 親フォルダの設定は持たない", async () => {
    const writer = recordingWriter();
    expect((await applySettingUpdate("services.google_drive_service_account", "{\"type\":\"service_account\"}", writer)).ok).toBe(true);
    expect((await applySettingUpdate("services.google_drive_parent_folder_id", "0AbCdEfGhIjK", writer)).ok).toBe(false);
    expect(writer.calls).toEqual([
      ["writeMeta", "services.google_drive_service_account", "{\"type\":\"service_account\"}"],
    ]);
  });

  it("session-end 回収猶予を DB 上書き可能な設定として書く", async () => {
    const writer = recordingWriter();
    expect((await applySettingUpdate("session.reaper_session_end_grace_sec", 180, writer)).ok).toBe(true);
    expect(writer.calls).toEqual([["writeMeta", "admin.reaper_session_end_grace_sec", "180"]]);
  });
});
