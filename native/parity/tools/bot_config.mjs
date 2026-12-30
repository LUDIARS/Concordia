// P8 の接続の設定 (Discord・Slack・GitHub) の期待値を TS 版で書き出す (計画の決定 53)。
//   node --experimental-transform-types --no-warnings native/parity/tools/bot_config.mjs > native/parity/fixtures/bot_config.json
// 動かすのは TS 版そのもの: src/discord/conn-config.ts・src/slack/config.ts・src/github/config.ts。表はメモリの Map、
// 暗号の箱は印を付けるだけの物 (暗号そのものの突き合わせは secret_box のテスト)。
import { register } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zod: true } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { discordConfigStatus, setDiscordConfig } = await load("discord/conn-config.ts");
const { getSlackAlwaysInvite, getSlackMemberMap, setSlackAlwaysInvite, setSlackConfig, setSlackMemberMap, slackConfigStatus } = await load("slack/config.ts");
const { createGithubWorkflowConfig } = await load("github/config.ts");

const MARK = "enc:v1:";
const box = { encrypt: (v) => `${MARK}${v}`, decrypt: (v) => v.slice(MARK.length) };
function table(rows = {}) {
  const map = new Map(Object.entries(rows).map(([k, v]) => [k, box.encrypt(v)]));
  const repo = {
    get: (key) => map.get(key) ?? null,
    set: async (key, value) => void map.set(key, value),
    delete: async (key) => map.delete(key),
    compareAndSwap: async () => false,
    transaction: async (fn) => fn(repo),
  };
  return { repo, rows: () => Object.fromEntries([...map].map(([k, v]) => [k, box.decrypt(v)])) };
}
const caught = async (fn) => {
  try {
    return { value: await fn() };
  } catch (error) {
    return { error: error.message };
  }
};

const discordEnv = { CONCORDIA_DISCORD_ENABLED: "1", CONCORDIA_DISCORD_TOKEN: "env-token", CONCORDIA_DISCORD_GUILD_ID: "111", CONCORDIA_DISCORD_APPLICATION_ID: "222",
  CONCORDIA_DISCORD_PERMISSION_REQUESTS_ENABLED: "1", CONCORDIA_DISCORD_MESSAGE_OPTIMIZATION_ENABLED: "0" };
const discordRows = { conn_enabled: "0", conn_token_enc: "db-token", conn_guild_id: "333", conn_application_id: "444", conn_permission_requests_enabled: "0",
  conn_message_optimization_enabled: "1" };
const slackEnv = { CONCORDIA_SLACK_ENABLED: "1", CONCORDIA_SLACK_CHANNEL_ID: "C1", CONCORDIA_SLACK_BOT_TOKEN: "xoxb-env", CONCORDIA_SLACK_APP_TOKEN: "xapp-env" };
const slackRows = { enabled: "0", channel_id: "C2", bot_token_enc: "xoxb-db", app_token_enc: "xapp-db" };

const out = {};
const cross = (env, rows) => [{ env: {}, rows: {} }, { env, rows: {} }, { env: {}, rows }, { env, rows }, { env, rows: Object.fromEntries(Object.entries(rows).slice(1, 3)) }];
out.discord_status = [...cross(discordEnv, discordRows), { env: { CONCORDIA_DISCORD_ENABLED: "true", CONCORDIA_DISCORD_TOKEN: " ", CONCORDIA_DISCORD_PERMISSION_REQUESTS_ENABLED: "no",
  CONCORDIA_DISCORD_MESSAGE_OPTIMIZATION_ENABLED: "" }, rows: { conn_enabled: "1" } }]
  .map((c) => ({ ...c, status: discordConfigStatus(table(c.rows).repo, box, c.env) }));
out.slack_status = cross(slackEnv, slackRows).map((c) => ({ ...c, status: slackConfigStatus(table(c.rows).repo, box, c.env) }));

// body は口の検査を通った物。口 (register-chat.ts・slack-admin.ts) と同じ名前の付け替えをしてから渡す
const discordPatch = (b) => ({ enabled: b.enabled, guildId: b.guild_id, applicationId: b.application_id, token: b.token, permissionRequestsEnabled: b.permission_requests_enabled,
  messageOptimizationEnabled: b.message_optimization_enabled });
const slackPatch = (b) => ({ enabled: b.enabled, channelId: b.channel_id, botToken: b.bot_token, appToken: b.app_token });
const written = async (rows, bodies, apply) => Promise.all(bodies.map(async (body) => {
  const t = table(rows);
  await apply(t.repo, body);
  return { rows, body, written: t.rows() };
}));
out.discord_patch = await written(discordRows, [{}, { enabled: true, guild_id: " 9 ", token: " t " }, { enabled: false, guild_id: null, application_id: "", token: "  " },
  { permission_requests_enabled: true, message_optimization_enabled: false }], (repo, b) => setDiscordConfig(repo, box, discordPatch(b)));
out.slack_patch = await written(slackRows, [{}, { enabled: true, channel_id: " C9 ", bot_token: " b " }, { channel_id: null, bot_token: "", app_token: " " }],
  (repo, b) => setSlackConfig(repo, box, slackPatch(b)));

out.member_map = await Promise.all([[], [{ discord_user_id: " 12345 ", slack_user_id: " U123 " }],
  [{ discord_user_id: "12345", slack_user_id: "U123" }, { discord_user_id: "67890", slack_user_id: "WABC" }, { discord_user_id: "12345", slack_user_id: "U999" }],
  [{ discord_user_id: "1234", slack_user_id: "U123" }], [{ discord_user_id: "12345", slack_user_id: "u123" }], [{ discord_user_id: "１２３４５", slack_user_id: "U123" }]]
  .map(async (entries) => {
    const t = table({ member_map_enc: "old" });
    const result = await caught(() => setSlackMemberMap(t.repo, box, entries));
    return { entries, ...result, written: t.rows() };
  }));
out.always_invite = await Promise.all([[], [" U123 ", "WABC", "U123"], ["U1"], ["C123"], [""]].map(async (user_ids) => {
  const t = table({ always_invite_enc: "old" });
  const result = await caught(() => setSlackAlwaysInvite(t.repo, box, user_ids));
  return { user_ids, ...result, written: t.rows() };
}));
// 書いた行のキーは TS 版の書き込みから取る (壊れた保存値の読み方を同じキーで見る)
const probe = table();
await setSlackMemberMap(probe.repo, box, [{ discord_user_id: "12345", slack_user_id: "U123" }]);
const [mapKey] = Object.keys(probe.rows());
await setSlackAlwaysInvite(probe.repo, box, ["U123"]);
const inviteKey = Object.keys(probe.rows()).find((k) => k !== mapKey);
const stored = ["", "[broken", "{}", "[1,null]", '[{"discord_user_id":"12345","slack_user_id":"U123"},{"discord_user_id":1}]', '[{"discord_user_id":"1","slack_user_id":"U123"}]', '["U123","W12"," U777 "]',
  '["U123",5]', '["bad"]', "null"];
out.stored = stored.map((value) => {
  const rows = { [mapKey]: value, [inviteKey]: value };
  const t = table(rows);
  return { rows, member_map: getSlackMemberMap(t.repo, box), always_invite: getSlackAlwaysInvite(t.repo, box) };
});

const github = (meta, env, secrets) => createGithubWorkflowConfig({ store: { get: (k) => meta[k] ?? null }, config: secrets.repo, secretBox: box, env });
const actors = [null, "", " a, B;c\nb ", "*", "x * y", '["Nyan","nyan"," b "]', "[broken", '["a",1]', '["*"]'];
const polls = [null, "", "0", "0.5", "1", "7.5", "abc", "99999", "1e2", "-3"];
out.github = [
  ...actors.map((v) => ({ meta: v === null ? {} : { "github.trusted_actors": v }, env: v === null ? { CONCORDIA_GITHUB_TRUSTED_ACTORS: "Env1 env2" } : {} })),
  ...polls.map((v) => ({ meta: v === null ? {} : { "github.poll_interval_min": v }, env: {} })),
  { meta: {}, env: { CONCORDIA_GITHUB_ISSUE_LABEL: " L ", CONCORDIA_GITHUB_POLL_MIN: "9", CONCORDIA_GITHUB_BASE_BRANCH: "dev", CONCORDIA_GITHUB_FIX_CALL_NAME: "fix" } },
  { meta: { "github.issue_label": "M", "github.base_branch": " trunk ", "github.fix_call_name": "  " }, env: { CONCORDIA_GITHUB_ISSUE_LABEL: "L" } },
].map((c) => {
  const config = github(c.meta, c.env, table());
  return { ...c, label: config.label(), trusted_actors: config.trustedActors(), poll_interval_min: Math.round(config.pollIntervalMs() / 60_000), base_branch: config.baseBranch(),
    fix_call_name: config.fixCallName() };
});
const secrets = table();
const writer = github({}, {}, secrets);
await writer.setWebhookSecret(" shared-secret ");
await writer.setRepoWebhookSecret("https://github.com/LUDIARS/Concordia.git", "repo-secret");
await writer.setRepoWebhookSecret("LUDIARS/Actio", "other-secret");
await writer.clearRepoWebhookSecret("ludiars/actio");
out.github_secrets = { written: secrets.rows(), has: ["LUDIARS/Concordia", "git@github.com:ludiars/concordia.git", "LUDIARS/Actio", ""].map((repo) => [repo, writer.hasRepoWebhookSecret(repo)]) };

process.stdout.write(`${JSON.stringify(out)}\n`);
