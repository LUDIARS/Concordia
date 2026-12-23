// P9 の 6 段め、閉じたチャンネル (個人相談 /hideout・報告用) の期待値を TS 版で書き出す (計画の決定 65)。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/private_rooms.mjs > native/parity/fixtures/private_rooms.json
// 動かすのは TS 版そのもの: src/discord/commands/hideout.ts と受付・台帳・Discord の側、src/api/private-channels.ts と作成の列。
// Discord は下の偽物 (JSON の状態と、discord.js の Guild のうち使う分)。C++ のテストは同じ状態を REST の形で返す。
// lost は「届いたが答えが失われた」、denied は「断られた」。
import crypto from "node:crypto";
import { register, syncBuiltinESMExports } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
let now = Date.parse("2026-12-24T00:00:00.000Z");
Date.now = () => now;
let sequence = 0;
crypto.randomUUID = () => `00000000-0000-4000-8000-${String(++sequence).padStart(12, "0")}`;
syncBuiltinESMExports();
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });

const load = (path) => import(new URL(path, new URL("../../../src/", import.meta.url)).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb } = await import("./ts-db.mjs");
const { HideoutRepo } = await load("db/hideout-repo.ts");
const { HideoutService } = await load("consultation/hideout/service.ts");
const { hideoutApproverRole } = await load("consultation/hideout/approver-role.ts");
const { hideoutDiscord } = await load("discord/hideout-discord.ts");
const hideout = (await load("discord/commands/hideout.ts")).default;
const { PrivateChannelsRepo } = await load("db/private-channels-repo.ts");
const { privateChannelsRouter } = await load("api/private-channels.ts");
const { createPrivateChannelProvisioner } = await load("discord/private-channel-provisioner.ts");

const id = (n) => String(100000000000000000n + BigInt(n));
class ApiError extends Error {
  constructor(status, code) { super(`discord ${status}`); this.code = code; }
}
class Coll extends Map {
  find(fn) { for (const v of this.values()) if (fn(v)) return v; return undefined; }
}
const state = {
  id: id(1), bot_id: id(60), members: [id(50), id(51), id(52), id(54), id(60)],
  channels: [
    { id: id(70), type: 4, name: "プライベート相談", parent_id: null, overwrites: [] },
    { id: id(71), type: 0, name: "general", parent_id: null, overwrites: [] },
  ],
  messages: [],
};
const out = { guild: structuredClone(state), config: { private_consult_category_id: id(70) }, roster: [id(51), id(53), id(60), id(51)], admin: id(50) };
const config = { ...out.config };
let nextId = 900;
let fail = {};
const denied = (op) => { if (fail[op] === "denied") throw new ApiError(403, 50013); };
const lost = (op) => { if (fail[op] === "lost") throw new Error("connection lost"); };
const BITS = { ViewChannel: 10n, SendMessages: 11n, EmbedLinks: 14n, AttachFiles: 15n, ReadMessageHistory: 16n, CreatePublicThreads: 35n, CreatePrivateThreads: 36n, SendMessagesInThreads: 38n };
const sum = (list) => String((list ?? []).reduce((a, b) => a | b, 0n));
const entries = (list) => list.map((o) => ({ id: o.id, type: o.type, allow: sum(o.allow), deny: sum(o.deny) }));
const guild = {
  id: state.id, client: { user: { id: state.bot_id } }, roles: { everyone: { id: state.id } },
  members: { async fetch(user) { if (!state.members.includes(user)) throw new ApiError(404, 10007); return { id: user }; } },
  channels: {
    get cache() { return new Coll(state.channels.map((c) => [c.id, view(c)])); },
    async fetch(channelId) {
      if (channelId === undefined) return this.cache;
      const found = this.cache.get(channelId);
      if (!found) throw new ApiError(404, 10003);
      return found;
    },
    async create({ name, type, parent, permissionOverwrites }) {
      denied("create");
      const channel = { id: id(nextId++), type, name, parent_id: parent ?? null, overwrites: entries(permissionOverwrites ?? []) };
      state.channels.push(channel);
      if (type === 0) lost("create");
      return view(channel);
    },
  },
};
function view(channel) {
  return {
    id: channel.id, type: channel.type, name: channel.name, parentId: channel.parent_id, guild, client: guild.client,
    async setName(name) { channel.name = name; },
    permissionOverwrites: {
      get cache() { return new Coll(channel.overwrites.map((o) => [o.id, { id: o.id, type: o.type }])); },
      async set(list) { channel.overwrites = entries(list); },
      async edit(target, flags, { type }) {
        denied("overwrite");
        let entry = channel.overwrites.find((o) => o.id === target);
        if (!entry) channel.overwrites.push((entry = { id: target, type, allow: "0", deny: "0" }));
        for (const [name, on] of Object.entries(flags)) {
          const bit = 1n << BITS[name];
          entry.allow = String(on ? BigInt(entry.allow) | bit : BigInt(entry.allow) & ~bit);
          entry.deny = String(on ? BigInt(entry.deny) & ~bit : BigInt(entry.deny) | bit);
        }
      },
      async delete(target) { channel.overwrites = channel.overwrites.filter((o) => o.id !== target); },
    },
    messages: {
      async fetch({ limit, before }) {
        const rows = state.messages.filter((m) => m.channel === channel.id && (!before || BigInt(m.id) < BigInt(before))).reverse().slice(0, limit);
        return new Coll(rows.map((m) => [m.id, { id: m.id, author: { id: m.author }, content: m.content }]));
      },
    },
    async send({ content, allowedMentions, nonce, enforceNonce }) {
      denied("send");
      const message = { id: id(nextId++), channel: channel.id, author: state.bot_id, content, parse: allowedMentions?.parse ?? null, nonce: nonce ?? null, enforce: enforceNonce ?? null };
      state.messages.push(message);
      lost("send");
      return message;
    },
  };
}

const { db, raw } = await openTsDb(load);
const log = { info() {}, warn() {} };
const store = (key, legacy) => ({ categoryId: () => config[key] ?? config[legacy] ?? null, setCategoryId: async (value) => { config[key] = value; } });
const port = () => hideoutDiscord(guild, { categoryStore: store("hideout_category_id"), rosterIds: () => out.roster, log });
let service = new HideoutService(new HideoutRepo(db), () => {});
const reports = new PrivateChannelsRepo(db);
const router = privateChannelsRouter({ repo: reports, adminUserId: () => out.admin, emit() {} });
const provisioner = createPrivateChannelProvisioner({ guild, repo: reports, categoryStore: store("private_category_id", "private_consult_category_id"), log });

const steps = [];
const add = (step) => {
  const { messages, channels } = structuredClone(state);
  steps.push({ at: now, ...step, channels, messages, config: { ...config },
    hideouts: raw.prepare("SELECT * FROM hideouts ORDER BY id").all().map((row) => ({ ...row })),
    reports: raw.prepare("SELECT * FROM private_channels ORDER BY id").all().map((row) => ({ ...row, error: row.error && /^(discord|connection)/.test(row.error) ? "discord" : row.error })) });
  fail = {};
  now += 1000;
};
// from は部屋の名前 (無ければ general)、at は消えたチャンネルの ID
const command = async (interactionId, action, actor, { from = "general", at = null, user = null, bot = false, fails = {} } = {}) => {
  fail = fails;
  let answer = null;
  const channel = at ?? state.channels.find((c) => c.name === from).id;
  await hideout.execute({
    id: interactionId, guild, channelId: channel, user: { id: actor }, options: { getSubcommand: () => action, getUser: () => ({ id: user, bot }) },
    deferReply: async () => {}, reply: async ({ content }) => { answer = content; }, editReply: async (reply) => { answer = typeof reply === "string" ? reply : reply.content; },
  }, { hideout: { service, channelPort: port }, log });
  add({ hideout: action, id: interactionId, actor, channel, user, bot, fail: fails, answer });
};
const recover = async (fails = {}) => {
  fail = fails;
  service = new HideoutService(new HideoutRepo(db), () => {});
  await service.recover(port(), guild.id);
  add({ recover: true, fail: fails });
};
const request = async (body) => {
  const { status, body: answer } = await callRoute(router, "POST", "/", body);
  add({ report: body, status, answer: JSON.parse(answer) });
  return JSON.parse(answer).id;
};
const provision = async (fails = {}) => {
  fail = fails;
  await provisioner.reconcile();
  add({ provision: true, fail: fails });
};

const A = id(801), B = id(802), C = id(803), roomA = `hideout-${A}`, roomB = `hideout-${B}`;
await command(A, "invite", id(50), { user: id(52) });
await command(A, "start", id(50));
await command(A, "start", id(50));
await command(A, "start", id(52));
await command(id(810), "invite", id(50), { from: roomA, user: id(52) });
await command(id(811), "invite", id(50), { from: roomA, user: id(52) });
await command(id(812), "invite", id(50), { from: roomA, user: id(59) });
await command(id(813), "invite", id(50), { from: roomA, user: id(60), bot: true });
await command(id(814), "close", id(52), { from: roomA });
await command(id(815), "remove", id(51), { from: roomA, user: id(50) });
await command(id(816), "remove", id(51), { from: roomA, user: id(52), });
await command(id(817), "invite", id(50), { from: roomA, user: id(52), fails: { overwrite: "denied" } });
await command(id(818), "remove", id(50), { from: roomA, user: id(51) });
await command(id(819), "invite", id(50), { from: roomA, user: id(54), fails: { overwrite: "denied" } });
await command(id(820), "invite", id(50), { from: roomA, user: id(54) });
await command(id(821), "close", id(50), { from: roomA, fails: { overwrite: "denied" } });
await recover({ overwrite: "denied" });
await recover();
await command(id(822), "invite", id(50), { from: roomA, user: id(52) });
await command(B, "start", id(51), { fails: { create: "lost" } });
await command(id(823), "close", id(51), { from: roomB });
await recover({ send: "lost" });
await command(id(824), "close", id(51), { from: roomB });
await recover();
await command(C, "start", id(52), { fails: { create: "denied" } });
await command(C, "start", id(52));
await recover();
const gone = state.channels.find((c) => c.name === roomB).id;
state.channels = state.channels.filter((c) => c.id !== gone);
steps.push({ gone });
await command(id(825), "close", id(51), { at: gone });
await command(id(826), "close", id(51), { at: gone });

await request([]);
await request({ name: "x", key: 1 });
await request({ name: "x", key: " " });
await request({ name: " !! " });
await request({ name: 3 });
await request({ name: "x", viewer_user_ids: ["12"] });
await request({ name: "x", viewer_user_ids: [] });
await request({ name: "x", viewer_user_ids: "1" });
await request({ name: "x", text: 5 });
await request({ name: "x", text: "あ".repeat(2001) });
await request({ name: "Report  For--Neco! ", text: " 最初の投稿 ", key: " k1 ", session_id: " s1 " });
await request({ name: "", key: "k1" });
await request({ name: "- 報告　その_１😀ＡÉ -", viewer_user_ids: [id(51), id(52), id(51)] });
await request({ name: "a".repeat(120), text: "", session_id: 4 });
await provision();
await provision();
await request({ name: "denied", text: "本文" });
await provision({ create: "denied" });
const half = await request({ name: "half", text: "本文" });
await provision({ send: "denied" });
raw.exec(`UPDATE private_channels SET status = 'pending', error = NULL, viewer_user_ids = '["${id(50)}","${id(52)}"]' WHERE id = '${half}'`);
steps.push({ reopened: half, viewers: [id(50), id(52)] });
await provision();
const views = [];
for (const target of [half, "prc_none"]) {
  const { status, body } = await callRoute(router, "GET", `/${target}`);
  views.push({ target, status, answer: JSON.parse(body) });
}
const department = (enabled, role) => JSON.stringify({ private: { enabled, approver_min_role: role } });
const roles = [[], ["{}"], [department(true, "manager"), department(false, "executive")], [department(true, "manager"), department(true, "executive")]]
  .map((rows) => ({ settings: rows, role: hideoutApproverRole(rows.map((settings_json) => ({ settings_json }))) }));
process.stdout.write(`${JSON.stringify({ ...out, steps, views, roles }, null, 1)}\n`);
process.exit(0);
