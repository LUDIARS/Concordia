// Domain: declarative-ui
// answers/settings.json を本物の Cc で確かめる時の見本。書き方は ../answers.mjs の頭。
// Discord の API は、この場の偽物が断る。Gateway にはつながらない。名前・ID・鍵は全部作り物で、鍵はその場で作る。
import { randomBytes } from "node:crypto";
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import http from "node:http";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { DatabaseSync } from "node:sqlite";
import { free_port } from "../../../native/tests/e2e/cernere.mjs";

const room = mkdtempSync(join(tmpdir(), "cc-ui-settings-")), HOUR = 3_600_000, made = () => randomBytes(24).toString("hex");
process.on("exit", () => rmSync(room, { recursive: true, force: true }));
// リアクションに割り当てるスキル。名前の使えない物は、読み取りの気付きになる
const skill = (name, head) => { mkdirSync(join(room, ".claude/skills", name), { recursive: true }); writeFileSync(join(room, ".claude/skills", name, "SKILL.md"), `---\nname: ${name}\n${head}---\n\n# ${name}\n`); };
skill("context-report", "description: 今どこまで進んだかを短くまとめる\n");
skill("tidy-notes", "description: メモを片づける\nmetadata:\n  rwf:\n    emoji: [\"🧹\"]\n    mode: headless\n");
skill("old..notes", "description: 使えない名前\n");

const discord = http.createServer((_, answer) => answer.writeHead(404, { "content-type": "application/json" }).end('{"message":"not found"}')).listen(0, "127.0.0.1");
await new Promise((done) => discord.once("listening", done));
discord.unref();
const [gateway, link] = [await free_port(), await free_port()];

export const env = {
  CONCORDIA_ADMIN_SETTINGS: "1", CONCORDIA_ORG_WRITE: "1", CONCORDIA_REACTIONS: "1", CONCORDIA_CRON_AGENTS: "1", CONCORDIA_INTERFACES: "1", CONCORDIA_KNOWLEDGE_FLOW: "1", CONCORDIA_LINE_WEBHOOK: "1",
  CONCORDIA_NEXUS_SETTINGS: "1", CONCORDIA_NEXUS_LOOP: "1", CONCORDIA_NEXUS_PROPOSALS: "1", CONCORDIA_NEXUS_OWNERS: (cc) => `site-1=${cc.cernere.user_id()},site-2=someone-else`,
  CONCORDIA_FEDERATION_LISTEN: "1", CONCORDIA_FEDERATION_LISTEN_HOST: "127.0.0.1", CONCORDIA_FEDERATION_LISTEN_PORT: String(link), CONCORDIA_WORKSPACE_ROOT: room,
  CONCORDIA_DISCORD_CHAT_RELAY: "1", CONCORDIA_DISCORD_ENABLED: "1", CONCORDIA_DISCORD_CONTROL_CHANNEL_ID: "300000000000000009", CONCORDIA_DISCORD_GATEWAY: "1", CONCORDIA_DISCORD_GUILD_ID: "100000000000000001", CONCORDIA_DISCORD_TOKEN: made(), CONCORDIA_DISCORD_API_BASE: `http://127.0.0.1:${discord.address().port}`, CONCORDIA_DISCORD_GATEWAY_URL: `ws://127.0.0.1:${gateway}`,
};

const counts = (waiting = 0) => ({ waiting, processing: 1, humanReply: 0, implementedReview: 0, failed: 0, timedOut: 0 });
const loop = (more) => JSON.stringify({ schemaVersion: 1, switchedOn: true, running: true, stampede: false, scope: "all-enabled", stopReasons: [], projects: [{ code: "Ex", enabled: true, counts: counts(3) }], categories: [{ label: "片づけ", enabled: false, counts: counts() }], totals: counts(3), slots: { used: 1, limit: 2 }, tasksState: "ready", claims: ["c-1"], ...more });
const grants = (...list) => JSON.stringify(list.map(([key, value]) => ({ key, value })));
const evaluation = { title: "題", technical: true, verdict: "採用候補", category: "道具", tags: ["速さ"], summary: "組み立てを速くする方法の記事です。", intent: "待ち時間を減らす", audience: "開発する人", difficulty: "低い", conditions: "同じ機械", comparison: "今の手順より速い", counterexamples: "小さい物では変わらない", rationale: "測った値がある", effect: "3 割速い", breakEven: null, measurements: [], claims: [], steps: [] };
const line = (name, more) => JSON.stringify({ name, url: "http://192.0.2.10:8080/hook", enabled: true, channel: "family", ...more });

let links = [], clientKey, asked;
export async function seed(cc) {
  // 変える口は管理トークンも要る (今の画面が付けている物)。この場では、いつも付ける
  const bare = cc.call.bind(cc);
  cc.call = (method, path, body, more = {}) => bare(method, path, body, { ...cc.asAdmin(), ...more });
  const now = Date.now(), sec = Math.floor(now / 1000);
  const good = async (made) => { const told = await made; if (told.status >= 300) throw new Error(`見本を入れられない: ${told.status} ${JSON.stringify(told.body).slice(0, 300)}`); return told.body; };
  await good(cc.act("settings.set", { updates: {
    "services.line_webhook_targets": [line("helper", { keywords: ["おてつだい", "ごほうび"] }), line("diary", { keywords: [] })],
    "services.discord_chat_relay_targets": [JSON.stringify({ name: "helper", url: "http://192.0.2.10:8080/chat", enabled: true, channelIds: ["300000000000000001"] })],
    "github.trusted_actors": ["example-user"], "workflow.reaction_enabled": true, "delegation.max_concurrency": 3,
  } }));
  await good(cc.call("PUT", "/v1/admin/slack/member-map", { entries: [{ discord_user_id: "200000000000000001", slack_user_id: "U0000000001" }] }));
  await good(cc.call("PUT", "/v1/admin/revisor/config", { workflow_token: made() }));
  await good(cc.call("PUT", "/v1/admin/line-webhook/channels/family/secrets/channel_secret", { value: made() }));
  await good(cc.call("PUT", "/v1/admin/line-webhook/services/helper/relay-token", { value: made() }));
  await good(cc.call("PUT", "/v1/admin/discord-chat-relay/targets/helper/secrets/relay_token", { value: made() }));
  await good(cc.act("knowledge.watch", { target: "https://discord.com/channels/100000000000000001/300000000000000002", enabled: true }));
  await good(cc.act("chat-rules.create", { id: "morning-note", description: "朝のひとこと", trigger_type: "tick", tick_sec: 3600, instructions: "朝の様子を短く伝える。", target: "chitchat", cooldown_sec: 60 }));
  for (const [name, content, version] of [["tidy-notes", "# メモを片づける\n\n- 古い物から見る\n", 0], ["tidy-notes", "# メモを片づける\n\n- 古い物から見る\n- 残す訳を書く\n", 1]]) await good(cc.act("dictionary.put", { kind: "skill", name, content, title: "メモの片づけ", summary: "メモを片づける手順", expected_version: version }));
  await good(cc.act("reactions.assign-skill", { emoji: "🧪", skill: "tidy-notes", mode: "headless" }));
  clientKey = (await good(cc.act("clients.create", { name: "試しの鍵", grants: ["cards:read"] }))).client.id;

  const db = new DatabaseSync(cc.dbPath), add = (table, row) => db.prepare(`INSERT INTO ${table} (${Object.keys(row).join(",")}) VALUES (${Object.keys(row).map(() => "?").join(",")})`).run(...Object.values(row));
  for (const [id, name] of [["site-1", "机の PC"], ["site-2", "居間の PC"], ["site-3", "新しい PC"]]) add("federation_sites", { site_id: id, name, token_enc: "x", status: "active", created_at: now });
  // オートループ
  add("nexus_loop_sites", { site_id: "site-1", running: 0, body: loop({ running: false, stopReasons: ["settings_not_approved"] }), received_at: now });
  add("nexus_loop_sites", { site_id: "site-2", running: 0, body: loop({ switchedOn: false, running: false, stopReasons: ["switched_off"], claims: [] }), received_at: now });
  for (const [id, state] of [["c-1", "held"], ["c-2", "unknown"]]) add("nexus_loop_claims", { reference: `actio:${id}`, project: "Ex", task_version: "v1", site_id: "site-1", claim_id: id, state, claimed_at: now - HOUR, updated_at: now });
  // Nexus の設定
  const old = grants(["curation.scheduled", true], ["auto_loop.projects", "Ex"], ["models.pins", { family: "claude", role: "main", modelId: "example-small" }]);
  add("nexus_settings_grants", { site_id: "site-1", revision: 2, approved: old, approved_by: cc.user, approved_at: now - 48 * HOUR, received: grants(["auto_loop.projects", "Ex"], ["chat.enabled", true], ["models.pins", { family: "claude", role: "main", modelId: "example-large" }]), received_at: now, declined: 0, since: now - HOUR });
  add("nexus_settings_grants", { site_id: "site-2", revision: 1, approved: "[]", received: grants(["auto_loop.enabled", true]), received_at: now, declined: 1, since: now - HOUR });
  // 定時ジョブの後、GitHub
  for (const [login, kind] of [["example-user", "author"], ["example-guest", "labeler"]]) add("github_actors", { login, display_login: login, last_kind: kind, last_repo: "example/alpha", last_issue_number: 12, seen_count: 2, first_seen_at: now - HOUR, last_seen_at: now });
  add("project_codes", { code: "Ex", project: "Example", repo_path: join(room, "example"), repo_origin: "example/alpha", added_by: "見本", created_at: sec, updated_at: sec, github_issue_workflow: 1 });
  // LINE のトーク
  for (const [talk, service, first] of [["C00000000000000000000000000000001", "helper", 1], ["C00000000000000000000000000000001", "diary", 0]]) links.push(Number(add("line_talk_links", { channel: "family", talk_id: talk, service, is_default: first, linked_at: now }).lastInsertRowid));
  // 巡回のルール (前の版の Cc が残した物)
  add("rules", { id: "trend-patrol", description: "技術の話題を 1 日に何度か紹介する", trigger_type: "tick", tick_sec: 1800, instructions: "素材から一つ、短い感想と出典を添える。", target: "chitchat", enabled: 1, added_at: sec - 86400, added_by: "human", config_version: 2, execution_mode: "patrol", last_posted_at: sec - 3600,
    action_config: JSON.stringify({ kind: "material-chat", source_ids: ["tendentia"], scope_key: "hq", filters: { genres: ["開発"], service_codes: ["Ex"], max_age_sec: 86400 }, renderer: "oneshot", quiet_hours: { start: "22:00", end: "09:30" }, max_chars: 240, llm_limit_per_day: 16, followup: { reply_enabled: true, reaction_threshold: 3, later_message_threshold: 4, min_wait_sec: 600, window_sec: 21600, max_unprompted: 1, max_replies: 4 } }) });
  // 辞書を入れた拠点と、直す提案、鍵の形が入った決まり
  const items = db.prepare("SELECT name, version, sha256 FROM org_dictionary_versions WHERE kind='skill' ORDER BY version").all();
  add("org_dictionary_installs", { site_id: "site-1", kind: "skill", name: items[0].name, version: items[0].version, sha256: items[0].sha256, decision: "installed", decided_at: now - HOUR, received_at: now });
  add("org_dictionary_installs", { site_id: "site-2", kind: "skill", name: items[1].name, version: items[1].version, sha256: items[1].sha256, decision: "declined", reason: "今は使わない", decided_at: now - HOUR, received_at: now });
  const change = (id, more) => add("nexus_change_proposals", { id, site_id: "site-1", proposal_id: id, kind: "skill", target_key: "tidy-notes", base_version: items[1].sha256, content: "# メモを片づける\n\n- 新しい物から見る\n- 残す訳を書く\n", fingerprint: id, reason: "新しい物から見る方が早く終わるため", shared_by_owner: 1, proposed_at: now - HOUR, received_at: now, state: "pending", ...more });
  change("p-take", {}); change("p-drop", { target_key: "new-skill", base_version: null }); change("p-old", { base_version: items[0].sha256 }); change("p-done", { state: "rejected", decided_at: now, decided_by: cc.user, note: "もう直した" });
  add("harness_rules", { id: "with-key", kind: "block", title: "鍵の入った決まり", description: `password = ${made()}`, created_at: sec, updated_at: sec });
  // 記事
  const article = (id, state, job) => { add("knowledge_flow_articles", { id, url: `https://example.com/articles/${id}`, state }); if (job) add("knowledge_flow_jobs", { article_id: id, request_id: `r-${id}`, ...job }); };
  const ready = { attempts: 1, page: JSON.stringify({ url: "https://example.com/articles/1", title: "組み立てを速くする 3 つの工夫", text: "本文", hash: "h" }), report: JSON.stringify({ evaluation, unavailable: [] }) };
  article(1, "review", ready); article(2, "review", ready); article(3, "review", ready); article(4, "open", { attempts: 99, error: "記事を読めませんでした" }); article(5, "open"); article(6, "done", ready);
  for (const id of [1, 2, 3, 4, 5, 6]) add("knowledge_flow_receipts", { team: "100000000000000001", channel: "discord:100000000000000001/300000000000000002", event_id: `e-${id}`, message_ts: `m-${id}`, thread_ts: "t", article_id: id, duplicate: 0 });
  add("knowledge_flow_decisions", { article_id: 6, action: "adopt", document: "# 組み立てを速くする", actor: "見本" });
  for (const kind of ["knowledge", "procedure"]) add("knowledge_flow_documents", { article_id: 6, kind, markdown: "# 組み立てを速くする\n" });
  for (const [id, state] of [["n-1", "failed"], ["n-2", "unknown"]]) add("knowledge_flow_notifications", { id, channel: "discord:100000000000000001/300000000000000002", thread: "t", text: "記事を受け付けました", state });
  db.close();
  asked = (await cc.read("nexus-settings.list")).data.sites.find((one) => one.siteId === "site-1").request.requestId;
}
export const reads = {
  "chat-rules.list": [{}, { head_office: "1" }], "chat-rules.versions": { id: "morning-note" }, "chat-rules.log": { limit: 200 },
  "dictionary.get": { kind: "skill", name: "tidy-notes" }, "dictionary.installs": [{}, { kind: "skill", name: "tidy-notes" }],
  "changes.list": [{ state: "pending" }, { state: "all", kind: "skill", limit: 200 }], "changes.get": [{ id: "p-take" }, { id: "p-old" }, { id: "p-done" }],
  "setup.guide": [{ provider: "claude-code" }, { provider: "codex-cli", repo_path: "/home/example/alpha" }, { provider: "gemini-cli" }],
};
export const acts = [
  ["settings.set", { updates: { "runtime.chat_muted": false } }], ["settings.set", { updates: { "delegation.max_concurrency": -1 } }, "rejected"], ["settings.set", { updates: { "services.tabula_url": "" } }],
  ["slack-bot.save", { enabled: false, channel_id: "C0000000001" }], ["slack-bot.save", { channel_id: null }], ["slack-bot.start", {}], ["slack-bot.restart", {}], ["slack-bot.stop", {}],
  ["discord-bot.save", { enabled: false, guild_id: "100000000000000001", application_id: null, permission_requests_enabled: true, message_optimization_enabled: false }], ["discord-bot.restart", {}], ["discord-bot.stop", {}], ["discord-bot.start", {}],
  ["revisor-link.clear", {}],
  ["auto-loop.release", { site_id: "site-1", claim_id: "c-1" }, "still_held"], ["auto-loop.release", { site_id: "site-1", claim_id: "c-2" }], ["auto-loop.release", { site_id: "site-1", claim_id: "c-9" }, "claim_not_found"],
  ["nexus-settings.approve", { site: "site-1", requestId: "old" }, "request_changed"], ["nexus-settings.decline", { site: "site-1", requestId: "old" }, "request_changed"], ["nexus-settings.decline", () => ({ site: "site-1", requestId: asked })], ["nexus-settings.approve", () => ({ site: "site-1", requestId: asked })], ["nexus-settings.revoke", { site: "site-1" }], ["nexus-settings.revoke", { site: "site-9" }, "site_not_found"],
  ["reactions.switch", { enabled: true }], ["reactions.map", { emoji: "🔥", action: "context" }], ["reactions.unmap", { emoji: "🔥" }], ["reactions.set-policy", { action: "context", subsidiary: true }], ["reactions.set-policy", { action: "context", subsidiary: null, capability: "merge_pr" }], ["reactions.set-policy", { action: "context", capability: null }],
  ["reactions.rescan-skills", {}], ["reactions.assign-skill", { emoji: "🧹", skill: "tidy-notes", mode: "headless", model: "haiku" }], ["reactions.unassign-skill", { emoji: "🧹" }], ["reactions.add-presets", {}], ["reactions.migrate", {}],
  ["jobs.set-agent", { name: "kaizen-daily", agent: "dots" }], ["jobs.set-agent", { name: "kaizen-daily", agent: "" }], ["jobs.set-limit", { minutes: 30 }],
  ["issue-webhook.issue", {}], ["issue-webhook.issue", { repo: "example/alpha" }], ["issue-webhook.clear", { repo: "example/alpha" }], ["issue-webhook.clear", {}],
  ["line-relay.clear-channel-secret", { channel: "family", field: "channel_secret" }], ["line-relay.clear-channel-secret", { channel: "none", field: "channel_secret" }, "unknown_channel"], ["line-relay.clear-relay-token", { service: "helper" }], ["line-relay.issue-push-token", { service: "helper" }], ["line-relay.switch-push", { service: "helper", enabled: true }], ["line-relay.clear-push-token", { service: "helper" }],
  ["line-relay.set-keywords", { service: "helper", keywords: ["おてつだい"] }], ["line-relay.set-keywords", { service: "none", keywords: [] }, "unknown_service"], ["line-relay.set-default", () => ({ id: String(links[1]) })], ["line-relay.unlink", () => ({ id: String(links[1]) })], ["line-relay.unlink", { id: "999" }, "unknown_link"], ["discord-relay.clear-token", { target: "helper", field: "relay_token" }],
  ["clients.list", {}], ["clients.calls", { limit: 100 }], ["clients.create", { name: "もう 1 つの鍵", grants: ["*:read"], owner_user_id: "someone" }], ["clients.revoke", () => ({ id: clientKey })], ["clients.revoke", () => ({ id: clientKey }), "not_found"],
  ["chat-rules.create", { id: "on-merge", trigger_type: "event", event_kind: "session.ended", instructions: "終わった走行を短く伝える。", enabled: false }], ["chat-rules.create", { id: "bad", trigger_type: "event", event_kind: "none", instructions: "試し" }, "rule_review_failed"],
  ["chat-rules.edit", { id: "morning-note", expected_revision: 1, instructions: "朝の様子を、もっと短く伝える。" }], ["chat-rules.edit", { id: "morning-note", expected_revision: 1, instructions: "試し" }, "revision_conflict"], ["chat-rules.toggle", { id: "morning-note" }], ["chat-rules.rollback", { id: "morning-note", expected_revision: 2, to_revision: 1 }], ["chat-rules.remove", { id: "on-merge", reason: "もう使わない" }], ["chat-rules.remove", { id: "none" }, "not_found"],
  ["dictionary.restore", { kind: "skill", name: "tidy-notes", version: 1, expected_version: 1 }, "version_conflict"], ["changes.accept", { id: "p-old", actor: "見本" }, "base_version_outdated"], ["changes.accept", { id: "p-take", actor: "見本", note: "ありがとう" }], ["changes.accept", { id: "p-take", actor: "見本" }, "proposal_already_decided"], ["changes.reject", { id: "p-drop", actor: "見本", reason: "もうある" }], ["dictionary.restore", { kind: "skill", name: "tidy-notes", version: 1, expected_version: 3 }],
  ["knowledge.auto-receive", { enabled: true }], ["knowledge.watch", { target: "T00000001/C00000001", enabled: true }], ["knowledge.adopt", { id: "1" }], ["knowledge.skill", { id: "2" }], ["knowledge.skip", { id: "3" }], ["knowledge.retry", { id: "4" }], ["knowledge.resend", { id: "1" }],
];
export const closed = {};
export const unseen = {};
