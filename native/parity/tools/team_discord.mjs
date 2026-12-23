// P9 の 3 段め、チームの Discord の機能の期待値を TS 版で書き出す (計画の決定 61)。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/team_discord.mjs > native/parity/fixtures/team_discord.json
// 動かすのは TS 版そのもの: 置き場作り・役職の付け外し (口とコマンド)・目標の告知・監査カードと報告カード・管理の操作面。
// Discord は下の FakeGuild (JSON の状態と、discord.js の Guild のうち TS 版が使う分)。C++ のテストは同じ状態を REST の形で返す。
// 手順ごとに落とす操作 (fail) を決められる。作ったチャンネルの ID は名前に読み替えて書き出す。
import { register } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb } = await import("./ts-db.mjs");
const { TeamsRepo } = await load("db/teams-repo.ts");
const { createTeamRoleAssignmentAudit } = await load("db/team-role-assignment-audit.ts");
const { createGoalDeliveryStore } = await load("db/team-goal-announcement-repo.ts");
const { createAssignTeamRole } = await load("team-role-assignments/assign.ts");
const { createAssignTeamRoleByTag } = await load("team-role-assignments/assign-by-tag.ts");
const { teamRoleGuild } = await load("discord/team-role-assignment-guild.ts");
const { listTeamRoleMembers } = await load("discord/team-role-member-list.ts");
const { teamRoleAssignmentRouter } = await load("api/team-role-assignment.ts");
const { teamsRouter, parseTeamSettings } = await load("api/teams.ts");
const { ensureTeamDiscordLayout } = await load("discord/team-provision.ts");
const { postTeamAuditCard } = await load("discord/team-audit-card.ts");
const { postTeamCard } = await load("discord/team-post-card.ts");
const { buildTeamAdminPanel, parseTeamAdminControlId } = await load("discord/team-admin-panel.ts");
const teamRole = (await load("discord/commands/team-role.ts")).default;
const teamGoal = (await load("discord/commands/team-goal.ts")).default;
const { eventBus } = await load("events.ts");

const ALL = (1n << 64n) - 1n;
const ADMIN = 1n << 3n;
const id = (n) => String(100000000000000000n + BigInt(n));
class ApiError extends Error {
  constructor(status, code) { super(`discord ${status}`); this.name = "DiscordAPIError"; this.status = status; this.code = code; }
}
class Coll extends Map {
  find(fn) { for (const v of this.values()) if (fn(v)) return v; return undefined; }
  filter(fn) { return new Coll([...this].filter(([, v]) => fn(v))); }
  map(fn) { return [...this.values()].map(fn); }
  first() { return this.values().next().value; }
}

const state = {
  id: id(1), owner_id: id(50), bot_id: id(60),
  roles: [
    { id: id(1), name: "@everyone", permissions: String((1n << 10n) | (1n << 11n)), position: 0 },
    { id: id(11), name: "Dev", permissions: "0", position: 1 },
    { id: id(12), name: "Lead", permissions: "0", position: 2 },
    { id: id(13), name: "Loud", permissions: "0", position: 3, hoist: true },
    { id: id(14), name: "Twice", permissions: "0", position: 4 },
    { id: id(15), name: "Twice", permissions: "0", position: 5 },
    { id: id(16), name: "High", permissions: "0", position: 20 },
    { id: id(17), name: "Other", permissions: "0", position: 6 },
    { id: id(21), name: "Ops", permissions: String(1n << 28n), position: 9 },
    { id: id(22), name: "Low ops", permissions: String(1n << 28n), position: 1 },
    { id: id(23), name: "Bot", permissions: String((1n << 28n) | (1n << 17n)), position: 10, managed: true },
  ],
  members: [
    { id: id(50), username: "owner", roles: [] },
    { id: id(51), username: "ops", roles: [id(21)] },
    { id: id(52), username: "lowops", roles: [id(22)] },
    { id: id(53), username: "plain", global_name: "ＤＥＶ・Plain", roles: [id(11)] },
    { id: id(54), username: "dev-x", nick: "【dev】 Lead", roles: [] },
    { id: id(55), username: "d_e_v", roles: [] },
    { id: id(56), username: "zz", nick: "名無し", global_name: "dev", roles: [] },
    { id: id(57), username: "LEAD-san", roles: [id(12)] },
    { id: id(60), username: "bot", roles: [id(23)] },
  ],
  channels: [
    { id: id(70), type: 4, name: "Core", parent_id: null, overwrites: [] },
    { id: id(71), type: 0, name: "general", parent_id: null, overwrites: [] },
    { id: id(72), type: 0, name: "目標", parent_id: id(70), overwrites: [] },
  ],
};
const out = { guild: structuredClone(state) };
let nextId = 900;
let fail = {};
let messages = [];
let messageCount = 0;
const check = (op) => { if (fail[op]) throw new ApiError(...fail[op]); };

const roleView = (role) => ({
  ...role, managed: !!role.managed, mentionable: !!role.mentionable, hoist: !!role.hoist, permissions: { bitfield: BigInt(role.permissions) },
  get editable() {
    const bot = memberView(state.members.find((m) => m.id === state.bot_id));
    return !role.managed && bot.permissions.has(1n << 28n) && bot.roles.highest.comparePositionTo(role) > 0;
  },
  comparePositionTo: (other) => role.position - other.position || (BigInt(role.id) < BigInt(other.id) ? 1 : -1),
});
const perms = (bits) => ({ bits, has: (wanted) => (Array.isArray(wanted) ? wanted : [wanted]).every((w) => (bits & w) === w) });
const base = (member) => {
  if (member.id === state.owner_id) return ALL;
  const bits = [state.id, ...member.roles].reduce((sum, r) => sum | BigInt(state.roles.find((x) => x.id === r)?.permissions ?? "0"), 0n);
  return bits & ADMIN ? ALL : bits;
};
const memberView = (member) => ({
  id: member.id, permissions: perms(base(member)),
  roles: {
    cache: new Coll(member.roles.map((r) => [r, true])),
    highest: [state.id, ...member.roles].map((r) => roleView(state.roles.find((x) => x.id === r))).reduce((a, b) => (b.comparePositionTo(a) > 0 ? b : a)),
  },
});
const channelView = (channel) => ({
  id: channel.id, type: channel.type, name: channel.name, parentId: channel.parent_id, guildId: state.id, isTextBased: () => channel.type === 0,
  async setName(name) { channel.name = name; return this; },
  permissionsFor(member) {
    let bits = base(state.members.find((m) => m.id === member.id));
    if (bits === ALL) return perms(bits);
    const own = (key) => channel.overwrites.find((o) => o.id === key);
    const apply = (list) => { for (const o of list) bits &= ~BigInt(o.deny); for (const o of list) bits |= BigInt(o.allow); };
    apply([own(state.id)].filter(Boolean));
    apply([...member.roles.cache.keys()].map(own).filter(Boolean));
    apply([own(member.id)].filter(Boolean));
    return perms(bits);
  },
  permissionOverwrites: {
    get cache() { return new Coll(channel.overwrites.map((o) => [o.id, { id: o.id, type: o.type }])); },
    async edit(target, flags, { type }) {
      let entry = channel.overwrites.find((o) => o.id === target);
      if (!entry) channel.overwrites.push((entry = { id: target, type, allow: "0", deny: "0" }));
      const bit = { ViewChannel: 1n << 10n, SendMessages: 1n << 11n, EmbedLinks: 1n << 14n, ReadMessageHistory: 1n << 16n };
      for (const [name, on] of Object.entries(flags)) {
        entry.allow = String(on ? BigInt(entry.allow) | bit[name] : BigInt(entry.allow) & ~bit[name]);
        entry.deny = String(on ? BigInt(entry.deny) & ~bit[name] : BigInt(entry.deny) | bit[name]);
      }
    },
    async delete(target) { channel.overwrites = channel.overwrites.filter((o) => o.id !== target); },
  },
  async send(payload) {
    check("send");
    const plain = JSON.parse(JSON.stringify(payload));
    messages.push({ channel: channel.name, embeds: plain.embeds, content: plain.content, components: plain.components, nonce: plain.nonce, roles: plain.allowedMentions?.roles ?? [], parse: plain.allowedMentions?.parse });
    const sentId = id(5000 + ++messageCount);
    return { id: sentId, author: { id: state.bot_id }, channelId: channel.id, content: fail.garble ? "x" : payload.content,
      mentions: { everyone: false, users: new Map(), roles: new Map((payload.allowedMentions?.roles ?? []).map((r) => [r, true])) } };
  },
});
const guild = {
  id: state.id, ownerId: state.owner_id,
  client: { user: { id: state.bot_id }, rest: { get: async () => { check("list"); return state.members.map(({ id: user, username, global_name, nick }) => ({ nick, user: { id: user, username, global_name } })); } } },
  roles: {
    everyone: { id: state.id },
    get cache() { return new Coll(state.roles.map((r) => [r.id, roleView(r)])); },
    async fetch() { check("roles"); return this.cache; },
    async create({ name }) { state.roles.push({ id: id(nextId++), name, permissions: "0", position: 1 }); },
  },
  members: {
    async fetch({ user }) {
      check(`member:${user}`);
      const found = state.members.find((m) => m.id === user);
      if (!found) throw new ApiError(404, 10007);
      return memberView(found);
    },
    async fetchMe() { return memberView(state.members.find((m) => m.id === state.bot_id)); },
    async addRole({ user, role }) { check("change"); state.members.find((m) => m.id === user).roles.push(role); },
    async removeRole({ user, role }) { check("change"); const m = state.members.find((x) => x.id === user); m.roles = m.roles.filter((r) => r !== role); },
  },
  channels: {
    get cache() { return new Coll(state.channels.map((c) => [c.id, channelView(c)])); },
    async fetch(channelId) {
      if (channelId === undefined || typeof channelId === "object") return this.cache;
      const found = this.cache.get(channelId);
      if (!found) throw new ApiError(404, 10003);
      return found;
    },
    async create({ name, type, parent, permissionOverwrites }) {
      const sum = (list) => String((list ?? []).reduce((a, b) => a | b, 0n));
      //Discord はテキストチャンネルの名前を小文字とハイフンに直す
      const channel = { id: id(nextId++), type, name: type === 0 ? name.toLowerCase().replaceAll(" ", "-") : name, parent_id: parent ?? null,
        overwrites: (permissionOverwrites ?? []).map((o) => ({ id: o.id, type: o.type, allow: sum(o.allow), deny: sum(o.deny) })) };
      state.channels.push(channel);
      return channelView(channel);
    },
  },
};
guild.roles.fetch = guild.roles.fetch.bind(guild.roles);

// ---- 登録 ----
const NOW = Date.parse("2026-12-24T00:00:00.000Z");
Date.now = () => NOW;
const { db, raw } = await openTsDb(load);
db.kind = "sqlite";
const team = (n, name, slug, sub, category, settings, suspended = "NULL") =>
  `('team_${String(n).repeat(32)}', '${name}', '${slug}', ${sub ? `'${sub}'` : "NULL"}, ${category ? `'${category}'` : "NULL"}, '${JSON.stringify(settings)}', ${suspended}, 1, 1)`;
const T = (n) => `team_${String(n).repeat(32)}`;
out.seed = [
  `INSERT INTO subsidiaries(id, name, enabled, guild_id, created_at, updated_at) VALUES ('s-1', 's-1', 0, NULL, 1, 1)`,
  `INSERT INTO teams(id, name, slug, subsidiary_id, discord_category_id, settings_json, suspended_at, created_at, updated_at) VALUES ${[
    team(1, "Core Team", "core", null, id(70), { discord_role_names: ["Dev", "Lead", "Loud", "Twice", "High", "Gone", "Fresh"].slice(0, 6), discord_member_tags: { Dev: ["dev"], Lead: ["ｌｅａｄ", " - "] }, extra_channels: ["雑談", "Mixed Case"] }),
    team(2, "Bravo", "bravo", null, id(999), { discord_role_names: ["Other", "Fresh"] }, "5"),
    team(3, "Sub", "sub", "s-1", null, { discord_role_names: ["Dev"] })].join(", ")}`,
  `INSERT INTO staff_members(platform, platform_user_id, display_name, role, first_seen_at, last_seen_at, updated_at) VALUES ('discord', '${id(51)}', 'a', 'manager', 1, 1, 1), ('discord', '${id(53)}', 'b', 'staff', 1, 1, 1), ('discord', '${id(59)}', 'c', 'executive', 1, 1, 1), ('slack', 'U1', 'd', 'manager', 1, 1, 1), ('discord', '${id(60)}', 'e', 'manager', 1, 1, 1)`,
];
for (const sql of out.seed) raw.exec(sql);
const teamsRepo = new TeamsRepo(db);
const log = { info: () => {}, warn: () => {} };

// ---- 置き場 ----
const names = () => Object.fromEntries(state.channels.map((c) => [c.id, c.name]));
//TS 版だけが作る「AI依頼」「AI作業」は除く (C++ 版はセッションを起こさない)
const snapshot = () => state.channels.filter((c) => !["ai依頼", "AI作業"].includes(c.name))
  .map((c) => ({ type: c.type, name: c.name, parent: names()[c.parent_id] ?? null, overwrites: [...c.overwrites].sort((a, b) => (a.id < b.id ? -1 : 1)) }))
  .sort((a, b) => (JSON.stringify(a) < JSON.stringify(b) ? -1 : 1));
const layout = async (n) => {
  const row = await teamsRepo.find(T(n));
  let error = null;
  await ensureTeamDiscordLayout({ guild, db, teamId: row.id, name: row.name }).catch((e) => { error = e.message; });
  const surfaces = raw.prepare("SELECT surface, channel_id FROM team_surfaces WHERE team_id = ? AND surface NOT IN ('AI依頼', 'AI作業') ORDER BY surface").all(row.id).map((r) => [r.surface, names()[r.channel_id]]);
  return { team: row.id, error, channels: snapshot(), surfaces, roles: state.roles.map((r) => r.name) };
};
out.layouts = [await layout(2)];
//名前がぶつかる役職 (Loud・Twice) があると、面を作った後で止まる
out.layouts.push(await layout(1));
raw.prepare("UPDATE teams SET settings_json = json_set(settings_json, '$.discord_role_names', json('[\"Dev\",\"Lead\"]')) WHERE id = ?").run(T(1));
//面のチャンネルを消し、管理の面の許可を崩してから合わせ直す
const management = state.channels.find((c) => c.name === "管理" && c.parent_id === id(70));
management.overwrites = [{ id: id(1), type: 0, allow: "1024", deny: "0" }, { id: id(21), type: 0, allow: "3072", deny: "0" }, { id: id(53), type: 1, allow: "1024", deny: "0" }, { id: id(51), type: 1, allow: "2048", deny: "1024" }];
state.channels = state.channels.filter((c) => !(c.name === "サウンド" && c.parent_id === id(70)));
out.layouts.push(await layout(1));
raw.prepare("UPDATE teams SET settings_json = json_set(settings_json, '$.discord_role_names', json('[\"Dev\",\"Lead\",\"Loud\",\"Twice\",\"High\",\"Gone\"]')) WHERE id = ?").run(T(1));

// ---- 役職の付け外し ----
const audit = createTeamRoleAssignmentAudit(db);
const findTeam = async (teamId) => {
  const row = await teamsRepo.find(teamId);
  const settings = row && parseTeamSettings(row);
  return row ? { subsidiaryId: row.subsidiary_id, roleNames: settings.discord_role_names ?? [], memberTags: settings.discord_member_tags } : null;
};
const lookup = (sub) => () => (sub === null ? guild : null);
const assign = createAssignTeamRole({ findTeam, guildFor: (sub) => teamRoleGuild(lookup(sub), teamsRepo, log), startAudit: audit.startAudit, recordResult: audit.recordResult });
const assignByTag = createAssignTeamRoleByTag({ findTeam, assign, listMembers: (sub) => listTeamRoleMembers(lookup(sub)) });
const router = teamRoleAssignmentRouter(teamsRepo, assign, assignByTag);
const events = [];
eventBus.on?.("event", (e) => events.push(e));
const cards = teamsRouter(teamsRepo, async () => {}, undefined, undefined, undefined);
out.steps = [];
const finish = (step) => {
  const sentTo = messages.map((m) => JSON.parse(JSON.stringify(m)));
  messages = [];
  fail = {};
  out.steps.push({ ...step, messages: sentTo });
};
const http = async (target, body, failing = {}) => {
  fail = failing;
  const isCard = target.endsWith("/cards");
  const answer = await callRoute(isCard ? cards : router, "POST", target, body);
  if (isCard && answer.status === 202) {
    const parsed = JSON.parse(answer.body);
    await postTeamCard({ guild, teamsRepo, log }, { teamId: parsed.team_id, kind: parsed.kind, title: body.title.trim(), body: body.body.trim() });
  }
  finish({ http: target, body: body ?? null, fail: failing, status: answer.status, answer: JSON.parse(answer.body) });
};
const ask = (over = {}) => ({ role_name: "Dev", action: "add", discord_user_ids: [id(55)], reason: "r", ...over });
const roles = `/${T(1)}/role-assignments`;
for (const body of [undefined, {}, ask({ role_name: "@x" }), ask({ action: "swap", more: 1 }), ask({ discord_user_ids: [] }), ask({ discord_user_ids: ["12", 5] }), ask({ reason: " ", dry_run: "no" }), ask({ role_name: "a\nb" })]) await http(roles, body);
await http(`/${T(9)}/role-assignments`, ask());
await http(`/${T(3)}/role-assignments`, ask());
for (const name of ["Nope", "Gone", "Twice", "Loud", "High"]) await http(roles, ask({ role_name: name }));
await http(roles, ask({ dry_run: true, discord_user_ids: [id(55), id(53), id(55), id(99)] }));
await http(roles, ask({ discord_user_ids: [id(55), id(53), id(99)] }));
await http(roles, ask({ action: "remove", role_name: " Dev ", discord_user_ids: [id(55), id(57)] }));
await http(roles, ask(), { roles: [403, 50013] });
await http(roles, ask(), { roles: [500, null] });
await http(roles, ask(), { change: [403, 50013] });
await http(roles, ask(), { change: [500, null] });
await http(roles, ask(), { [`member:${id(55)}`]: [500, null] });
await http(roles, ask(), { [`member:${id(55)}`]: [403, null] });
for (const body of [{}, ask(), { role_name: "Dev", action: "remove", reason: "r" }]) await http(`${roles}/by-tag`, body);
await http(`/${T(9)}/role-assignments/by-tag`, { role_name: "Dev", action: "add", reason: "r" });
await http(`/${T(3)}/role-assignments/by-tag`, { role_name: "Dev", action: "add", reason: "r" });
await http(`${roles}/by-tag`, { role_name: "Nope", action: "add", reason: "r" });
await http(`${roles}/by-tag`, { role_name: "Gone", action: "add", reason: "r" });
await http(`${roles}/by-tag`, { role_name: "Dev", action: "add", reason: "r" }, { list: [403, null] });
await http(`${roles}/by-tag`, { role_name: "Dev", action: "add", reason: "r" }, { list: [500, null] });
await http(`${roles}/by-tag`, { role_name: "Dev", action: "add", reason: "r", dry_run: true });
await http(`${roles}/by-tag`, { role_name: "Dev", action: "add", reason: "r" });
await http(`${roles}/by-tag`, { role_name: "Lead", action: "add", reason: "r" });

// ---- 報告カード ----
for (const [target, body] of [["nope", {}], ["core", undefined], ["core", { kind: "question", title: "", body: "x", more: 1 }], ["core", { kind: "standup", title: "t".repeat(201), body: "" }], ["core", { kind: "standup", title: " 朝礼 ", body: "本文 @everyone" }],
  [T(1), { kind: "issue-hypothesis", title: "案", body: "あ".repeat(3801) }], ["core", { kind: "task-kanban", title: "k", body: "b" }], ["core", { kind: "meeting", title: "m", body: "b" }], ["core", { kind: "delay", title: "d", body: "b" }],
  ["core", { kind: "review", title: "r", body: "b" }], ["sub", { kind: "adjust", title: "a", body: "b" }], ["sub", { kind: "standup", title: "s", body: "b" }]]) await http(`/${target}/cards`, body);

// ---- コマンド ----
const interact = async (spec, name, { actor = id(51), guildId = state.id, channel = "目標", options, manage = true }, failing = {}) => {
  fail = failing;
  let answer = null;
  const channelId = state.channels.find((c) => c.name === channel && c.parent_id === id(70))?.id ?? id(71);
  const get = (key) => options[key] ?? null;
  const reply = async (r) => { answer = r.content; };
  await spec.execute({
    guildId, channelId, user: { id: actor }, memberPermissions: perms(manage ? 1n << 28n : 0n), reply, editReply: reply, deferReply: async () => {},
    options: { getString: get, getBoolean: get, getUser: (key) => ({ id: get(key) }), getRole: (key) => ({ id: get(key) }) },
  }, { guild, teams: teamsRepo, assignTeamRole: assign, teamGoalAnnouncements: { store: createGoalDeliveryStore(db), isActive: () => true }, log });
  finish({ command: name, actor, guild: guildId, channel, manage, options, fail: failing, content: answer.replaceAll(channelId, "CHANNEL") });
};
const role = (over, more = {}, failing = {}) => interact(teamRole, "team-role", { ...more, options: { team: "core", role: "Dev", action: "add", member: id(55), reason: "r", ...over } }, failing);
await role({}, { manage: false });
await role({}, { guildId: id(2) });
for (const over of [{ team: "nope" }, { team: "sub" }, { reason: " " }, { role: "Nope" }, { dry_run: true }, {}, {}, { action: "remove" }, { member: id(99) }]) await role(over);
await role({}, { actor: id(52) });
await role({}, { actor: id(53) });
await role({}, { actor: id(50) });
await role({ action: "remove" }, {}, { change: [403, 1] });
const goal = (over, more = {}, failing = {}) => interact(teamGoal, "team-goal", { ...more, options: { team: "core", role: id(11), key: "k-1", body: " 目標です ", ...over } }, failing);
await goal({}, { manage: false });
for (const over of [{ key: "a b" }, { team: "sub" }, { role: id(17) }, { role: id(13) }, { role: id(1) }, { body: "@Here" }, { body: " " }, {}, {}, { body: "違う" }]) await goal(over);
await goal({ key: "k-2" }, { channel: "ai通知" });
await goal({ key: "k-2" }, { actor: id(53) });
await goal({ key: "k-2" }, { actor: id(52), });
await goal({ key: "k-3" }, {}, { send: [500, null] });
await goal({ key: "k-3" });
await goal({ key: "k-4" }, {}, { garble: true });
await goal({ key: "k-5" }, {}, { roles: [500, null] });
raw.exec(`INSERT INTO team_surfaces(team_id, surface, channel_id) SELECT '${T(3)}', '目標', channel_id FROM team_surfaces WHERE team_id = '${T(1)}' AND surface = '目標'`);
await goal({ key: "k-6" });

// ---- 監査カードと操作面 ----
const teamRow = await teamsRepo.find(T(1));
for (const input of [{ kind: "created", eventId: "e1", teamId: T(1), name: teamRow.name, slug: teamRow.slug, ts: 1 }, { kind: "changed", eventId: "e2", teamId: T(1), fields: ["name", "repos"], ts: 1 }, { kind: "changed", eventId: "e2", teamId: T(1), fields: ["name"], ts: 1 }]) {
  await postTeamAuditCard({ guild, teamsRepo, log }, input);
  finish({ audit: input });
}
const many = Array.from({ length: 27 }, (_, i) => ({ id: T(1), name: i === 3 ? "長".repeat(90) : `T${i}`, slug: `t${i}`, suspended_at: i % 2 ? 1 : null }));
const panel = (rows) => JSON.parse(JSON.stringify(buildTeamAdminPanel(rows)));
out.panels = [[], many.slice(0, 6), many].map((teams) => ({ teams, panel: panel(teams) }));
out.controls = ["teamadm:suspend:" + T(1), "teamadm:resume:" + T(2), "teamadm:stop:" + T(1), "teamadm:suspend:team_x", "teamadm:suspend:" + T(1) + ":x", "test:merge:1", ""].map((custom) => ({ custom, control: parseTeamAdminControlId(custom) }));
out.audits = raw.prepare("SELECT a.team_id, a.guild_id, a.actor, a.role_id, a.action, a.dry_run, a.error, o.discord_user_id, o.status, o.reason FROM team_role_assignment_audits a LEFT JOIN team_role_assignment_outcomes o ON o.audit_id = a.id ORDER BY a.rowid, o.rowid").all();
out.announcements = raw.prepare("SELECT team_id, request_key, message_id FROM team_goal_announcements ORDER BY rowid").all();
out.members = state.members.map((m) => ({ id: m.id, roles: [...m.roles].sort() }));
process.stdout.write(`${JSON.stringify(out, null, 1)}\n`);
