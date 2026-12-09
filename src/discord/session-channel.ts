// session.registered / lost / ended に応じて Discord channel を CRUD する.
//
// レイアウト方針 (2026-05-29 〜):
//   - 「sessions」 カテゴリ = active/lost セッションの会話 channel
//   - 「状態」 カテゴリ = cost + status-card (状態ボード) のみ。 セッション会話
//     channel は置かない (= 状態ボードがセッション channel で溢れるのを防ぐ)
//   - 「閉じた」 (ended) セッションは channel を **archive カテゴリへ移動** + ⚪ prefix
//     (削除しない。 会話ログを残す。 2026-06-01 にユーザ指示で「削除→アーカイブ」 へ変更)
//
// 旧方針 (2026-05-28) は session channel も状態カテゴリに作っていたが、 状態ボード
// にセッション channel が混ざる問題があったため sessions カテゴリへ戻した.
//
// 5min cooldown (実測値は 5-10 分。 Discord API は 2 rename / 10min と公称) を
// DB の last_rename_ts で守る. cooldown 内の rename は skip され、 次回 event
// で再試行される. 短期 idle↔active 振動は emoji 変更しない (= rename しない).

import fs from "node:fs";
import path from "node:path";
import type { Guild, TextChannel } from "discord.js";
import { ChannelType } from "discord.js";
import { lockPrivateChannel } from "./private-channel-discord.js";
import type { DiscordConfigSnapshot } from "./config.js";
import type {
  DiscordConfigRepo,
  DiscordSessionChannelsRepo,
  DiscordSessionChannelRow,
  DiscordSessionStatus,
} from "../db/discord-repo.js";
import {
  buildSessionChannelName,
  roleSlug,
} from "./formatter.js";
import type { ChannelDisplayState } from "../db/discord-repo.js";
import type { WebhookPool } from "./webhook-pool.js";
import { buildDiscordWebhookIdentity } from "./webhook-identity.js";
import { forumWorkPhase, type ForumWorkPhase } from "./forum-title.js";
import {
  buildForumThreadTitle,
  type ForumSessionThread,
  buildForumStarterContent,
  createForumSessionThread,
  fetchForumSessionThread,
  hasForumSessionState,
  updateForumSessionState,
  updateForumSessionTitle,
} from "./forum-session.js";
import type { Awaitable } from "../shared/awaitable.js";

/** session-status-card.ts と key を揃える (循環 import 回避のためここで再定義). */
const STATUS_CARD_CHANNEL_KEY_PREFIX = "session_status_channel_id:";

const RENAME_COOLDOWN_SEC = 5 * 60;

export interface SessionChannelDeps {
  readWorkPhase?: (sessionId: string) => Awaitable<ForumWorkPhase>;
  guild: Guild;
  layout: DiscordConfigSnapshot;
  repo: DiscordSessionChannelsRepo;
  log: { info: (m: string) => void; warn: (m: string) => void };
  /** ended → archive 時に当該 channel の webhook を解放するため (任意)。 */
  webhooks?: WebhookPool;
}

/** session.registered → channel 作成 + 🟢 prefix + active マーク. */
export async function onSessionRegistered(
  deps: SessionChannelDeps,
  input: {
    sessionId: string;
    agentType: string | null;
    delegationEmoji?: string | null;
    roleLabel: string | null;
    repoPath?: string | null;
    branch?: string | null;
    model?: string | null;
    effortLevel?: string | null;
    fastMode?: boolean | null;
    currentTask?: string | null;
    projectCode?: string | null;
    projectCodes?: string[];
    surfaceLabel?: "Session" | "TaskWorkflow";
    delegationRunId?: string | null;
    webhookName?: string | null;
    webhookAvatarUrl?: string | null;
  },
): Promise<void> {
  const existing = await deps.repo.findBySessionId(input.sessionId);
  if (existing) {
    if (existing.status !== "active") {
      await onSessionStatusChanged(deps, { sessionId: input.sessionId, status: "active" });
    }
    return; // 既知 (再 register など)
  }

  // 名前 = 🟢<エージェント絵文字>-<role>。作業内容は title_renamed で後から body に載る。
  const nameBody = roleSlug(input.roleLabel ?? "anon");
  const name = buildSessionChannelName("active", input.agentType, nameBody, input.delegationEmoji);
  try {
    if (deps.layout.forumMode) {
      if (!deps.webhooks) throw new Error("Session forum requires WebhookPool");
      const repoPath = input.repoPath?.trim() || "unknown";
      const identity = buildDiscordWebhookIdentity({
        model: input.model,
        provider: input.agentType,
        configuredName: input.webhookName,
        currentTask: input.currentTask,
        roleLabel: input.roleLabel,
        fallbackName: input.agentType,
        delegationEmoji: input.delegationEmoji,
      });
      const created = await createForumSessionThread(deps.guild, deps.layout.sessionForumId, deps.webhooks, {
        sessionId: input.sessionId,
        repoPath,
        workPhase: await deps.readWorkPhase?.(input.sessionId),
        branch: input.branch ?? null,
        model: input.model ?? null,
        effortLevel: input.effortLevel ?? null,
        fastMode: input.fastMode ?? null,
        projectCode: formatProjectCodes(input.projectCodes, input.projectCode),
        summary: input.currentTask ?? null,
        fallbackLabel: input.roleLabel ?? input.agentType ?? "session",
        delegationEmoji: input.delegationEmoji,
        surfaceLabel: input.surfaceLabel,
        delegationRunId: input.delegationRunId,
        webhookName: identity.username,
        webhookAvatarUrl: identity.avatarURL ?? input.webhookAvatarUrl ?? null,
      });
      await deps.repo.upsert({
        session_id: input.sessionId,
        channel_id: created.thread.id,
        channel_kind: "thread",
        status: "active",
        display_state: "active",
        agent_type: input.agentType ?? null,
        name_body: nameBody,
        delegation_emoji: input.delegationEmoji ?? null,
        surface_message_id: created.starterMessageId,
      });
      await deps.repo.setWebhook(input.sessionId, created.webhookId, created.webhookToken);
      deps.log.info(`session-forum: created ${created.thread.name} via webhook for ${input.sessionId}`);
      await ensureEagerWebhook(deps, input.sessionId);
      return;
    }
    const created = await deps.guild.channels.create({
      name,
      type: ChannelType.GuildText,
      parent: deps.layout.sessionsCategoryId,
      topic: `session ${input.sessionId}`,
    });
    await deps.repo.upsert({
      session_id: input.sessionId,
      channel_id: created.id,
      channel_kind: "channel",
      status: "active",
      display_state: "active",
      agent_type: input.agentType ?? null,
      name_body: nameBody,
      delegation_emoji: input.delegationEmoji ?? null,
    });
    deps.log.info(`session-channel: created #${created.name} for ${input.sessionId}`);

    // セッション spawn (= channel 作成) と同時に webhook も eager 作成し token を
    // 永続化する。 これで以降の egress は getForSession の DB-token パスに直行し、
    // 初回 egress 時の遅延作成 (= cache miss 並行到来による thundering-herd 対策の
    // in-flight / 既存再利用ロジック。 バグの温床) を実質踏まなくなる。 ここで
    // 失敗しても getForSession 側の遅延作成が fallback として残るので best-effort。
    await ensureEagerWebhook(deps, input.sessionId);
  } catch (e) {
    deps.log.warn(`session-channel: create failed for ${input.sessionId}: ${(e as Error).message}`);
  }
}

async function ensureEagerWebhook(deps: SessionChannelDeps, sessionId: string): Promise<void> {
  if (!deps.webhooks) return;
  const wh = await deps.webhooks.getForSession(sessionId);
  deps.log.info(
    wh
      ? `session-channel: webhook ready (eager) for ${sessionId}`
      : `session-channel: eager webhook create failed for ${sessionId} (will retry lazily)`,
  );
}

/**
 * 開いている (アーカイブされていない) スレッドを 1 回だけ読んでキャッシュへ載せる。読めたら true。
 * 読めた後は「キャッシュに無いスレッド = 既に閉じている」と判断でき、終了済みの全スレッドを
 * 1 件ずつ取り直さずに済む (2026-11-17: 約 3,000 件を毎回取り直し、起動時の 1 回に 57 分かかっていた)。
 * 読めなければ従来どおり 1 件ずつ確かめる。
 */
async function prefetchActiveThreads(deps: SessionChannelDeps): Promise<boolean> {
  try {
    await deps.guild.channels.fetchActiveThreads();
    return true;
  } catch {
    return false;
  }
}

/** lost / ended 照合 1 回分の結果。 drifted = 束縛行より sessions 側が先に X になっていた件数。 */
export interface SessionStatusReconcileResult {
  scanned: number;
  drifted: number;
  reconciled: number;
}

/**
 * 束縛行か sessions のどちらかが X の行を、 Discord 側の archive が済んでいなければ X へ寄せる。
 * sessions の状態は照合の頭で 1 回だけ JOIN して Set にする。 以前は行ごとに sessions.metadata を
 * parse しており、 ended の履歴に比例して本社で 1 回 1.9 秒イベントループを止めていた (FS-16)。
 * 束縛行が既に X の行 (endDiscordSessionChannels が DB だけ閉じた行) も、 archive の修復のため
 * 今までどおり needsArchive に通す。
 */
async function reconcileSessionStatusChannels(
  deps: SessionChannelDeps,
  status: "lost" | "ended",
  needsArchive: (row: DiscordSessionChannelRow, activeThreadsKnown: boolean) => boolean,
): Promise<SessionStatusReconcileResult> {
  await deps.guild.channels.fetch().catch(() => null);
  const activeThreadsKnown = await prefetchActiveThreads(deps);
  const rows = await deps.repo.listAll();
  const drifted = new Set(await deps.repo.listSessionStatusDrift(status));
  let reconciled = 0;
  for (const row of rows) {
    if (row.status !== status && !drifted.has(row.session_id)) continue;
    if (!needsArchive(row, activeThreadsKnown)) continue;
    await onSessionStatusChanged(deps, { sessionId: row.session_id, status });
    reconciled += 1;
  }
  return { scanned: rows.length, drifted: drifted.size, reconciled };
}

export async function reconcileEndedSessionChannels(
  deps: SessionChannelDeps,
): Promise<SessionStatusReconcileResult> {
  return reconcileSessionStatusChannels(deps, "ended", (row, known) => needsEndedArchiveReconcile(deps, row, known));
}

/** sessions 行が retention 等で消えた active channel を archive して終了扱いにする。 */
export async function reconcileOrphanedSessionChannels(
  deps: SessionChannelDeps & { dryRun?: boolean },
): Promise<{ scanned: number; reconciled: number; channel_ids: string[] }> {
  const rows = await deps.repo.findOrphanedSessionChannels();
  const channelIds = rows.map((row) => row.channel_id);
  if (deps.dryRun) {
    deps.log.info(`session-channel: orphan reconcile dry-run scanned=${rows.length} channel_ids=${channelIds.join(",")}`);
    return { scanned: rows.length, reconciled: 0, channel_ids: channelIds };
  }
  for (const row of rows) {
    await onSessionStatusChanged(deps, { sessionId: row.session_id, status: "ended" });
  }
  return { scanned: rows.length, reconciled: rows.length, channel_ids: channelIds };
}

export async function reconcileLostSessionChannels(
  deps: SessionChannelDeps,
): Promise<SessionStatusReconcileResult> {
  return reconcileSessionStatusChannels(deps, "lost", (row, known) => needsLostArchiveReconcile(deps, row, known));
}

export async function reconcileActiveSessionForumThreads(
  deps: SessionChannelDeps & {
    restoreMissing: (sessionId: string) => Promise<void>;
    listActiveSessionIds?: () => Awaitable<readonly string[]>;
  },
): Promise<{ scanned: number; reconciled: number }> {
  const rows = (await deps.repo.listActive()).filter((row) => row.channel_kind === "thread");
  let reconciled = 0;
  for (const row of rows) {
    let thread: ForumSessionThread | null;
    try {
      thread = await fetchForumSessionThread(deps.guild, row.channel_id);
    } catch (error) {
      deps.log.warn(`session-forum: active thread fetch failed ${row.channel_id}: ${(error as Error).message}`);
      continue;
    }
    if (thread) {
      if (thread.archived) {
        await updateForumSessionState(thread, "active");
        reconciled += 1;
      }
      continue;
    }
    await deps.repo.deleteBySessionId(row.session_id);
    try {
      await deps.restoreMissing(row.session_id);
      if (!await deps.repo.findBySessionId(row.session_id)) {
        throw new Error("replacement surface was not persisted");
      }
      reconciled += 1;
    } catch (error) {
      await deps.repo.upsert({
        session_id: row.session_id,
        channel_id: row.channel_id,
        channel_kind: row.channel_kind,
        webhook_id: row.webhook_id,
        webhook_token: row.webhook_token,
        status: row.status,
        display_state: row.display_state,
        agent_type: row.agent_type,
        name_body: row.name_body,
        delegation_emoji: row.delegation_emoji,
        surface_message_id: row.surface_message_id,
      });
      deps.log.warn(`session-forum: active thread restore failed ${row.session_id}: ${(error as Error).message}`);
    }
  }
  const activeSessionIds = [...new Set(await deps.listActiveSessionIds?.() ?? rows.map((row) => row.session_id))];
  for (const sessionId of activeSessionIds) {
    if (await deps.repo.findBySessionId(sessionId)) continue;
    try {
      await deps.restoreMissing(sessionId);
      if (!await deps.repo.findBySessionId(sessionId)) {
        throw new Error("replacement surface was not persisted");
      }
      reconciled += 1;
    } catch (error) {
      deps.log.warn(`session-forum: missing active surface restore failed ${sessionId}: ${(error as Error).message}`);
    }
  }
  return { scanned: activeSessionIds.length, reconciled };
}

async function fetchSessionTextChannel(
  deps: SessionChannelDeps,
  channelId: string,
): Promise<TextChannel | null> {
  const cached = deps.guild.channels.cache.get(channelId);
  if (cached?.type === ChannelType.GuildText) return cached as TextChannel;
  if (cached) return null;
  try {
    const fetched = await deps.guild.channels.fetch(channelId);
    if (fetched?.type === ChannelType.GuildText) return fetched as TextChannel;
  } catch (e) {
    deps.log.warn(`session-channel: channel fetch failed ${channelId}: ${(e as Error).message}`);
  }
  return null;
}

/** 終了・消失したプライベート相談: 閲覧は残して書き込みを止め、 webhook を返す (archive へは移さない)。 */
async function closePrivateConsultChannel(
  deps: SessionChannelDeps,
  row: DiscordSessionChannelRow,
  status: "ended" | "lost",
): Promise<void> {
  await deps.repo.setStatus(row.session_id, status);
  await deps.repo.setDisplayState(row.session_id, status);
  const ch = await fetchSessionTextChannel(deps, row.channel_id);
  if (ch) {
    try {
      await lockPrivateChannel(ch, { log: deps.log });
      deps.log.info(`session-channel: locked private consultation ${row.channel_id} for ${status} ${row.session_id}`);
    } catch (e) {
      deps.log.warn(`session-channel: private consultation lock failed for ${row.session_id}: ${(e as Error).message}`);
    }
  }
  if (status === "ended" && deps.webhooks && (row.webhook_id || row.webhook_token)) {
    try {
      await deps.webhooks.purgeChannel(row.channel_id);
      await deps.repo.clearWebhook(row.session_id);
    } catch (e) {
      deps.log.warn(`session-channel: webhook purge failed for ${row.session_id}: ${(e as Error).message}`);
    }
  }
}

/**
 * プライベート相談のチャンネルか (spec/feature/tech-consultation.md §4)。 archive へ移すとカテゴリの権限に
 * 同期して閉じた overwrite が外れるので、 移動・改名の対象から外し、 終了時は書き込みだけ止める。
 */
function isPrivateConsultChannel(deps: SessionChannelDeps, ch: { parentId: string | null } | null | undefined): boolean {
  const categoryId = deps.layout.privateCategoryId;
  return Boolean(categoryId) && ch?.parentId === categoryId;
}

function needsEndedArchiveReconcile(
  deps: SessionChannelDeps,
  row: DiscordSessionChannelRow,
  activeThreadsKnown = false,
): boolean {
  if (row.channel_kind === "thread") {
    if (row.status !== "ended" || row.display_state !== "ended") return true;
    const thread = deps.guild.channels.cache.get(row.channel_id);
    if (thread?.type === ChannelType.PublicThread) return thread.archived !== true;
    // 開いているスレッドを読めていれば、キャッシュに無いものは既に閉じている。
    return !activeThreadsKnown;
  }
  if (row.status !== "ended" || row.display_state !== "ended") return true;
  if (row.webhook_id || row.webhook_token) return true;
  const ch = deps.guild.channels.cache.get(row.channel_id);
  if (!ch || ch.type !== ChannelType.GuildText) return false;
  if (isPrivateConsultChannel(deps, ch)) return false;
  const endedName = buildSessionChannelName("ended", row.agent_type, row.name_body ?? "session", row.delegation_emoji);
  return ch.parentId !== deps.layout.archiveCategoryId || ch.name !== endedName;
}

function needsLostArchiveReconcile(
  deps: SessionChannelDeps,
  row: DiscordSessionChannelRow,
  activeThreadsKnown = false,
): boolean {
  if (row.channel_kind === "thread") {
    if (row.status !== "lost" || row.display_state !== "lost") return true;
    const thread = deps.guild.channels.cache.get(row.channel_id);
    if (thread?.type === ChannelType.PublicThread && thread.parent?.type === ChannelType.GuildForum) {
      return !hasForumSessionState(thread, "lost");
    }
    return thread ? true : !activeThreadsKnown;
  }
  if (row.status !== "lost" || row.display_state !== "lost") return true;
  const ch = deps.guild.channels.cache.get(row.channel_id);
  if (!ch || ch.type !== ChannelType.GuildText) return false;
  if (isPrivateConsultChannel(deps, ch)) return false;
  const lostName = buildSessionChannelName("lost", row.agent_type, row.name_body ?? "session", row.delegation_emoji);
  return ch.parentId !== deps.layout.archiveCategoryId || ch.name !== lostName;
}

/**
 * session.lost / session.ended に応じた channel 操作.
 *  - ended → channel を archive カテゴリへ移動 + ⚪ prefix (削除しない、 会話ログ保全)
 *  - lost  → channel を archive カテゴリへ移動 + 🟥 prefix (削除しない、 会話ログ保全)
 *  - active への復帰 → emoji 更新 (状態カテゴリにいる前提)
 */
export async function onSessionStatusChanged(
  deps: SessionChannelDeps,
  input: { sessionId: string; status: DiscordSessionStatus },
): Promise<void> {
  const row = await deps.repo.findBySessionId(input.sessionId);
  if (!row) return;
  if (row.status === input.status && input.status === "active") return;

  if (row.channel_kind === "thread") {
    const displayState: ChannelDisplayState = input.status === "active" ? "active" : input.status;
    await deps.repo.setStatus(input.sessionId, input.status);
    await deps.repo.setDisplayState(input.sessionId, displayState);
    try {
      const thread = await fetchForumSessionThread(deps.guild, row.channel_id);
      if (!thread) {
        deps.log.warn(`session-forum: thread ${row.channel_id} not found for ${input.sessionId}`);
        return;
      }
      await updateForumSessionState(thread, displayState);
      deps.log.info(`session-forum: ${input.sessionId} state=${displayState}`);
    } catch (e) {
      deps.log.warn(`session-forum: state update failed for ${input.sessionId}: ${(e as Error).message}`);
    } finally {
      if (input.status === "ended" || input.status === "lost") {
        deps.webhooks?.releaseSession(input.sessionId);
      }
    }
    return;
  }

  if ((input.status === "ended" || input.status === "lost")
    && isPrivateConsultChannel(deps, await fetchSessionTextChannel(deps, row.channel_id))) {
    await closePrivateConsultChannel(deps, row, input.status);
    return;
  }

  // ended は archive カテゴリへ移動 (削除しない / rename cooldown を経由しない).
  // DB row は status=ended で残す — 会話チャンネルと対応を保持し続ける.
  if (input.status === "ended") {
    await deps.repo.setStatus(input.sessionId, "ended");
    await deps.repo.setDisplayState(input.sessionId, "ended");
    const ch = await fetchSessionTextChannel(deps, row.channel_id);
    if (ch) {
      try {
        const endedName = buildSessionChannelName("ended", row.agent_type, row.name_body ?? "session", row.delegation_emoji);
        await ch.edit({
          name: endedName,
          parent: deps.layout.archiveCategoryId,
          reason: `session ${input.sessionId} ended → archive`,
        });
        deps.log.info(
          `session-channel: archived #${endedName} (${row.channel_id}) for ended ${input.sessionId}`,
        );
      } catch (e) {
        // 失敗しても channel は消えない (sessions カテゴリに残るだけ). best-effort.
        deps.log.warn(
          `session-channel: archive move failed for ${input.sessionId}: ${(e as Error).message}`,
        );
      }
    }
    // archived channel が webhook budget (1 channel 15 個) を握り続けないよう、
    // ended 時に当該 channel の bot webhook を解放し DB の token も消す。best-effort.
    if (deps.webhooks && (row.webhook_id || row.webhook_token)) {
      try {
        const purged = await deps.webhooks.purgeChannel(row.channel_id);
        await deps.repo.clearWebhook(input.sessionId);
        if (purged > 0) {
          deps.log.info(`session-channel: purged ${purged} webhook(s) on archived channel ${row.channel_id}`);
        }
      } catch (e) {
        deps.log.warn(`session-channel: webhook purge failed for ${input.sessionId}: ${(e as Error).message}`);
      }
    }
    return;
  }

  // lost は archive カテゴリへ移動 (削除しない / rename cooldown を経由しない).
  if (input.status === "lost") {
    await deps.repo.setStatus(input.sessionId, "lost");
    await deps.repo.setDisplayState(input.sessionId, "lost");
    const ch = await fetchSessionTextChannel(deps, row.channel_id);
    if (ch) {
      try {
        const lostName = buildSessionChannelName("lost", row.agent_type, row.name_body ?? "session", row.delegation_emoji);
        if (ch.parentId !== deps.layout.archiveCategoryId || ch.name !== lostName) {
          await ch.edit({
            name: lostName,
            parent: deps.layout.archiveCategoryId,
            reason: `session ${input.sessionId} lost -> archive`,
          });
          deps.log.info(
            `session-channel: archived #${lostName} (${row.channel_id}) for lost ${input.sessionId}`,
          );
        }
      } catch (e) {
        deps.log.warn(
          `session-channel: lost archive move failed for ${input.sessionId}: ${(e as Error).message}`,
        );
      }
    }
    return;
  }

  // active への復帰は emoji rename + sessions カテゴリへ戻す.
  const newDisplayState: ChannelDisplayState = input.status; // "active"
  await deps.repo.setStatus(input.sessionId, input.status);
  await deps.repo.setDisplayState(input.sessionId, newDisplayState);

  // rename rate limit guard
  if (!await deps.repo.tryClaimRename(input.sessionId, RENAME_COOLDOWN_SEC)) {
    deps.log.info(
      `session-channel: rename deferred for ${input.sessionId} (cooldown < ${RENAME_COOLDOWN_SEC}s)`,
    );
    return;
  }

  const ch = deps.guild.channels.cache.get(row.channel_id);
  if (!ch || ch.type !== ChannelType.GuildText) {
    deps.log.warn(`session-channel: channel ${row.channel_id} not found`);
    return;
  }

  // DB に保存済みの agent_type / name_body から再構築 — チャンネル名パース不要。
  const newName = buildSessionChannelName(
    newDisplayState,
    row.agent_type,
    row.name_body ?? "session",
    row.delegation_emoji,
  );

  try {
    // sessions カテゴリに無い channel (旧レイアウトで状態カテゴリに作られた遺物
    // 含む) はついでに sessions カテゴリへ移動する
    const patch: { name: string; parent?: string; reason: string } = {
      name: newName,
      reason: `session ${input.sessionId} → ${input.status}`,
    };
    if (ch.parentId !== deps.layout.sessionsCategoryId) {
      patch.parent = deps.layout.sessionsCategoryId;
    }
    await ch.edit(patch);
    deps.log.info(`session-channel: ${input.sessionId} renamed to #${newName}`);
  } catch (e) {
    deps.log.warn(`session-channel: rename failed for ${input.sessionId}: ${(e as Error).message}`);
  }
}

/**
 * 状態カテゴリの整理: cost + status-card channel 以外を削除する.
 * (2026-05-29 〜 session 会話 channel は sessions カテゴリに移したため、 状態
 *  カテゴリに正規に残るのは cost と status-card のみ。 旧レイアウトで状態カテゴリ
 *  に作られた session channel は session_channels テーブルに載っているので
 *  knownChannelIds 経由で削除対象から除外され、 次の status 変化時に
 *  onSessionStatusChanged が sessions カテゴリへ移動する。)
 *
 * status-card channel (\`session-status-card.ts\` が `session_status_channel_id:*`
 * key で configRepo に持つ \`<base>-status\` channel) は、 session_channels テーブル
 * には載っていないので、 configRepo を見て known set に追加する。
 * これを忘れると起動時 boot sweep が **稼働中** の status-card channel を消し、
 * 直後の \`upsertSessionStatusCard\` が Unknown Channel で死ぬ (2026-05-28 実害)。
 *
 * sweeper から定期実行する想定. 過去レイアウトの sessions / archive カテゴリの
 * channel は触らない (新規は state にしか生成しない).
 */
export async function pruneStatusCategoryChannels(
  deps: SessionChannelDeps & { configRepo: DiscordConfigRepo },
): Promise<{
  scanned: number;
  deleted: number;
}> {
  await deps.guild.channels.fetch().catch(() => null);
  const allChannels = deps.guild.channels.cache.filter(
    (c) => c.parentId === deps.layout.statusCategoryId,
  );
  const knownChannelIds = new Set<string>(
    (await deps.repo.listAll()).map((r) => r.channel_id),
  );
  knownChannelIds.add(deps.layout.costChannelId);
  // 運用チャンネルは sweep 削除対象から除外する。
  knownChannelIds.add(deps.layout.activityChannelId);
  knownChannelIds.add(deps.layout.monitorChannelId);
  knownChannelIds.add(deps.layout.prQueueChannelId);
  // @implements spec/feature/service-status-channel.md CC-SS-08
  if (deps.layout.serviceStatusChannelId) knownChannelIds.add(deps.layout.serviceStatusChannelId);
  // status-card channel は configRepo に保存されている (session_status_channel_id:*).
  for (const [key, value] of Object.entries(deps.configRepo.all())) {
    if (!key.startsWith(STATUS_CARD_CHANNEL_KEY_PREFIX)) continue;
    if (value) knownChannelIds.add(value);
  }
  let deleted = 0;
  for (const ch of allChannels.values()) {
    if (knownChannelIds.has(ch.id)) continue;
    try {
      await ch.delete("status-category sweep (orphan)");
      deleted += 1;
      deps.log.info(`session-channel: pruned orphan #${ch.name} (${ch.id}) from status category`);
    } catch (e) {
      deps.log.warn(
        `session-channel: prune failed for ${ch.id}: ${(e as Error).message}`,
      );
    }
  }
  return { scanned: allChannels.size, deleted };
}

/** 1 カテゴリのチャンネル上限 (Discord 仕様)。 これ以上は作れないため stale を間引く。 */
export const DISCORD_CATEGORY_CHANNEL_LIMIT = 50;
const STALE_CHANNEL_MS = 48 * 60 * 60 * 1000; // 最終更新がこれより前なら退避対象

/**
 * sessions / archive カテゴリで「最終更新が 48h より前」のチャンネルを、
 * 会話ログをファイルへ保存してから削除する (カテゴリの 50 チャンネル上限対策)。
 *
 * - 稼働中 (status=active) の session チャンネルは保護 (削除しない)。
 * - 保存に失敗したチャンネルは削除しない (ログ消失を防ぐ best-effort 保全)。
 * - 起動時 + 1 時間ごとに呼ぶ想定。
 */
export async function archiveStaleChannels(
  deps: SessionChannelDeps & { logsDir?: string; force?: boolean },
): Promise<{ scanned: number; archived: number }> {
  await deps.guild.channels.fetch().catch(() => null);
  const targetCategories = new Set([deps.layout.sessionsCategoryId, deps.layout.archiveCategoryId]);
  const activeChannelIds = new Set(
    (await deps.repo.listActive()).map((r) => r.channel_id),
  );
  const baseDir = path.join(deps.logsDir ?? path.join(process.cwd(), "logs"), "channel-archives");
  const now = Date.now();

  const channels = deps.guild.channels.cache.filter(
    (c) => c.type === ChannelType.GuildText && c.parentId !== null && targetCategories.has(c.parentId),
  );
  let archived = 0;
  let scanned = 0;
  for (const ch of channels.values()) {
    if (ch.type !== ChannelType.GuildText) continue;
    scanned += 1;
    if (activeChannelIds.has(ch.id)) continue; // 稼働中は残す
    const lastTs = await lastActivityTs(ch as TextChannel);
    if (!deps.force && now - lastTs < STALE_CHANNEL_MS) continue; // まだ新しい (force 時はスキップ)
    let saved = false;
    try {
      saved = await exportChannelLog(ch as TextChannel, baseDir, lastTs);
    } catch (e) {
      deps.log.warn(`channel-archive: export failed #${ch.name} (${ch.id}): ${(e as Error).message}`);
    }
    if (!saved) continue; // 保存できなければ消さない
    try {
      await ch.delete("stale >48h: archived to file");
      archived += 1;
      deps.log.info(`channel-archive: saved+deleted #${ch.name} (${ch.id})`);
    } catch (e) {
      deps.log.warn(`channel-archive: delete failed #${ch.name} (${ch.id}): ${(e as Error).message}`);
    }
  }
  return { scanned, archived };
}

/** チャンネルの最終アクティビティ時刻 (最新メッセージ ts、 無ければ作成時刻)。 */
async function lastActivityTs(ch: TextChannel): Promise<number> {
  try {
    const msgs = await ch.messages.fetch({ limit: 1 });
    const latest = msgs.first();
    if (latest) return latest.createdTimestamp;
  } catch {
    /* fetch 失敗 → 作成時刻にフォールバック */
  }
  return ch.createdTimestamp ?? Date.now();
}

/** チャンネルの全メッセージを古い順に Markdown ファイルへ保存する。 成功で true。 */
async function exportChannelLog(ch: TextChannel, baseDir: string, lastTs: number): Promise<boolean> {
  const collected: string[] = [];
  let before: string | undefined;
  const MAX = 5000; // 安全上限
  for (let i = 0; i < MAX / 100; i++) {
    const batch = await ch.messages.fetch({ limit: 100, ...(before ? { before } : {}) });
    if (batch.size === 0) break;
    for (const m of batch.values()) {
      const ts = new Date(m.createdTimestamp).toISOString();
      const author = m.author?.username ?? m.author?.id ?? "unknown";
      const body = m.content?.trim() ?? "";
      const extra = m.embeds.length > 0 ? ` [embeds:${m.embeds.length}]` : "";
      collected.push(`[${ts}] ${author}: ${body}${extra}`);
    }
    before = batch.last()?.id;
    if (batch.size < 100) break;
  }
  collected.reverse(); // 古い順
  await fs.promises.mkdir(baseDir, { recursive: true });
  const safe = ch.name.replace(/[^\w.\-ぁ-んァ-ヶ一-龠]/g, "_").slice(0, 60);
  const day = new Date(lastTs).toISOString().slice(0, 10);
  const file = path.join(baseDir, `${safe}-${ch.id}-${day}.md`);
  const header = `# ${ch.name} (${ch.id})\n# archived ${new Date().toISOString()} / messages ${collected.length}\n\n`;
  await fs.promises.writeFile(file, header + collected.join("\n") + "\n", "utf8");
  return true;
}

/**
 * /rename や current_task で決まったタイトル (= 作業内容) を Discord channel 名 + topic に反映。
 * 名前 = `<現在の状態絵文字><エージェント絵文字>-<作業内容>`。状態絵文字 (作業中⚙️ / 緑🟢 等) は
 * 既存名から引き継ぎ、エージェント絵文字 + body だけ更新する。`[]` は body から除去される。
 */
export async function onSessionTitleChanged(
  deps: SessionChannelDeps,
  input: { sessionId: string; title: string; agentType: string | null; forceRename?: boolean; projectCode?: string | null; projectCodes?: string[] },
): Promise<void> {
  const row = await deps.repo.findBySessionId(input.sessionId);
  if (!row) return;
  if (row.channel_kind === "thread") {
    if (row.name_locked === 1) return;
    try {
      const thread = await fetchForumSessionThread(deps.guild, row.channel_id);
      if (!thread) return;
      const newBody = titleToChannelBase(input.title);
      const nextName = await updateForumSessionTitle(
        thread,
        formatProjectCodes(input.projectCodes, input.projectCode),
        input.title,
        row.delegation_emoji,
        await deps.readWorkPhase?.(input.sessionId) ?? forumWorkPhase(thread.name ?? ""),
      );
      await deps.repo.setDisplayState(input.sessionId, row.display_state, input.agentType, newBody);
      deps.log.info(`session-forum: title updated for ${input.sessionId} name=${nextName}`);
    } catch (e) {
      deps.log.warn(`session-forum: title update failed for ${input.sessionId}: ${(e as Error).message}`);
    }
    return;
  }
  const ch = deps.guild.channels.cache.get(row.channel_id);
  if (!ch || ch.type !== ChannelType.GuildText) return;
  // /ch_name で名前を固定している場合は title (= 処理内容) でリネームしない。
  // topic だけ更新し、 チャンネル名はユーザ指定名を維持する。 プライベート相談のチャンネルも
  // 内容を含めない名前のまま保つ (tech-consultation.md §4)。
  const locked = row.name_locked === 1 || isPrivateConsultChannel(deps, ch);
  try {
    // status が ended/lost ならその状態を優先、active なら DB の display_state (作業中含む) を維持。
    const state = row.status === "active" ? (row.display_state ?? "active") : row.status;
    const newBody = titleToChannelBase(input.title);
    const nextName = buildSessionChannelName(state, input.agentType, newBody, row.delegation_emoji);
    // チャンネル名リネームは明示的に要求された時だけ行う (forceRename=true)。
    // AI の title-suggestion 由来 (Lictor 自動) はリネームせず topic のみ更新し、
    // チャンネル名は初回リポ選択時の名前を保つ。明示リネームは 🔹/📎 リアクション等で行う。
    const patch: { topic: string; reason: string; name?: string } = {
      topic: `${input.title.slice(0, 120)} | session ${input.sessionId}`,
      reason: `session title updated: ${input.sessionId}`,
    };
    if (input.forceRename && !locked) {
      patch.name = nextName;
    }
    await ch.edit(patch);
    if (input.forceRename && !locked) {
      await deps.repo.setDisplayState(input.sessionId, state as ChannelDisplayState, input.agentType, newBody);
      deps.log.info(
        `session-channel: title+name updated for ${input.sessionId} topic=ok name=${nextName}`,
      );
    } else {
      deps.log.info(
        `session-channel: topic updated for ${input.sessionId} (name preserved)`,
      );
    }
  } catch (e) {
    deps.log.warn(`session-channel: title update failed for ${input.sessionId}: ${(e as Error).message}`);
  }
}

/**
 * 作業状態 (作業中⚙️ ⟷ 緑🟢) をチャンネル名の状態絵文字で切り替える。
 * Discord の rename レート制限 (2回/10分) に合わせ tryClaimRename の cooldown で best-effort。
 * session status が active のときだけ作用 (lost/ended は上書きしない)。エージェント絵文字 +
 * body は保持し、先頭の状態絵文字だけ差し替える。
 */
export async function onSessionWorkState(
  deps: SessionChannelDeps,
  input: { sessionId: string; working: boolean },
): Promise<void> {
  const row = await deps.repo.findBySessionId(input.sessionId);
  if (!row || row.status !== "active") return;
  const desired: ChannelDisplayState = input.working ? "working" : "active";
  if ((row.display_state ?? "active") === desired) return; // 既にその状態
  if (row.channel_kind === "thread") {
    try {
      const thread = await fetchForumSessionThread(deps.guild, row.channel_id);
      if (!thread) return;
      await updateForumSessionState(thread, desired);
      await deps.repo.setDisplayState(input.sessionId, desired);
      deps.log.info(`session-forum: ${input.sessionId} work-state=${desired}`);
    } catch (e) {
      deps.log.warn(`session-forum: work-state update failed for ${input.sessionId}: ${(e as Error).message}`);
    }
    return;
  }
  const ch = deps.guild.channels.cache.get(row.channel_id);
  if (!ch || ch.type !== ChannelType.GuildText) return;
  if (isPrivateConsultChannel(deps, ch)) {
    // プライベート相談のチャンネル名は変えない (状態だけ記録する)。
    await deps.repo.setDisplayState(input.sessionId, desired);
    return;
  }
  // rename rate limit guard — cooldown 内は skip (= 次の状態変化/title で収束)。
  if (!await deps.repo.tryClaimRename(input.sessionId, RENAME_COOLDOWN_SEC)) {
    deps.log.info(
      `session-channel: work-state rename deferred for ${input.sessionId} (cooldown)`,
    );
    return;
  }
  try {
    // DB に保存済みの agent_type / name_body から再構築 — チャンネル名パース不要。
    const newName = buildSessionChannelName(desired, row.agent_type, row.name_body ?? "session", row.delegation_emoji);
    await ch.edit({ name: newName, reason: `session ${input.sessionId} work-state=${desired}` });
    await deps.repo.setDisplayState(input.sessionId, desired);
    deps.log.info(`session-channel: ${input.sessionId} work-state → #${newName}`);
  } catch (e) {
    deps.log.warn(`session-channel: work-state rename failed for ${input.sessionId}: ${(e as Error).message}`);
  }
}

/**
 * /ch_name — チャンネル名 (body) をユーザ指定値で固定する。
 * name_body を locked 値に更新し name_locked=1 を立てた上で、 現在の状態絵文字 +
 * エージェント絵文字を保ったまま即リネームする。 以後は title (処理内容) による
 * 自動リネームを受け付けない (onSessionTitleChanged が locked を見て抑止)。
 *
 * 戻り値は実際に採用した body (空入力時は "session" にフォールバック)。
 */
export async function onSessionChannelNameLocked(
  deps: SessionChannelDeps,
  input: { sessionId: string; name: string; agentType: string | null },
): Promise<{ ok: boolean; name?: string; reason?: string }> {
  const row = await deps.repo.findBySessionId(input.sessionId);
  if (!row) return { ok: false, reason: "not_a_session_channel" };
  if (row.channel_kind === "thread") {
    const body = titleToChannelBase(input.name);
    try {
      const thread = await fetchForumSessionThread(deps.guild, row.channel_id);
      if (!thread) return { ok: false, reason: "channel_missing" };
      await deps.repo.setNameLock(input.sessionId, body);
      const projectCode = /(?:^|\s)\[([^\]]+)]\s*/.exec(thread.name)?.[1] ?? "Session";
      const lockedName = buildForumThreadTitle(
        projectCode,
        input.name.trim() || "session",
        row.delegation_emoji,
        await deps.readWorkPhase?.(input.sessionId) ?? forumWorkPhase(thread.name ?? ""),
      );
      await thread.setName(lockedName, `session ${input.sessionId} name locked via /ch_name`);
      return { ok: true, name: thread.name };
    } catch (e) {
      deps.log.warn(`session-forum: name-lock failed for ${input.sessionId}: ${(e as Error).message}`);
      return { ok: true, name: input.name.slice(0, 100), reason: "rename_deferred" };
    }
  }
  const ch = deps.guild.channels.cache.get(row.channel_id);
  if (!ch || ch.type !== ChannelType.GuildText) return { ok: false, reason: "channel_missing" };

  const body = titleToChannelBase(input.name);
  // DB を先に固定 — 以降の自動リネームを確実に抑止する (rename API が失敗しても lock は残す)。
  await deps.repo.setNameLock(input.sessionId, body);

  const state = row.status === "active" ? (row.display_state ?? "active") : row.status;
  const agentType = input.agentType ?? row.agent_type;
  const newName = buildSessionChannelName(state, agentType, body, row.delegation_emoji);
  try {
    await ch.edit({ name: newName, reason: `session ${input.sessionId} name locked via /ch_name` });
    deps.log.info(`session-channel: name locked for ${input.sessionId} → #${newName}`);
    return { ok: true, name: newName };
  } catch (e) {
    // Discord の rename レート制限 (2回/10min) 等で失敗しても lock 自体は有効。
    // 次の状態変化 (work-state/status) 時に locked body で反映される。
    deps.log.warn(`session-channel: name-lock rename failed for ${input.sessionId}: ${(e as Error).message}`);
    return { ok: true, name: newName, reason: "rename_deferred" };
  }
}

/** Forum thread の初回メッセージを repo / branch / 状態カードの正本へ同期する。 */
export async function updateSessionSurfaceMetadata(
  deps: SessionChannelDeps,
  input: {
    sessionId: string;
    repoPath: string;
    branch: string | null;
    model?: string | null;
    effortLevel?: string | null;
    fastMode?: boolean | null;
    statusCardChannelId?: string | null;
    surfaceLabel?: "Session" | "TaskWorkflow";
    delegationRunId?: string | null;
  },
): Promise<void> {
  const row = await deps.repo.findBySessionId(input.sessionId);
  if (!row || row.channel_kind !== "thread") return;
  const thread = await fetchForumSessionThread(deps.guild, row.channel_id);
  if (!thread) return;
  if (!row.surface_message_id) {
    throw new Error(`Forum session webhook surface is missing: ${input.sessionId}`);
  }
  if (!deps.webhooks) {
    throw new Error(`Forum session webhook pool is unavailable: ${input.sessionId}`);
  }
  const updated = await deps.webhooks.editForSession(
    input.sessionId,
    row.surface_message_id,
    buildForumStarterContent(deps.guild.id, input),
  );
  if (!updated) throw new Error(`Forum session webhook surface update failed: ${input.sessionId}`);
}

function titleToChannelBase(title: string): string {
  const s = title
    .toLowerCase()
    .replace(/[\[\]]+/g, "-")
    .replace(/[^a-z0-9\u3040-\u30ff\u3400-\u9fff-]+/g, "-")
    .replace(/-+/g, "-")
    .replace(/^-|-$/g, "")
    .slice(0, 88);
  return s || "session";
}

function formatProjectCodes(codes: readonly string[] | undefined, fallback: string | null | undefined): string {
  const distinct = [...new Set((codes ?? []).map((code) => code.trim()).filter(Boolean))];
  if (distinct.length === 0) return fallback?.trim() || "Session";
  if (distinct.length <= 4) return distinct.join("+");
  return `${distinct.slice(0, 4).join("+")}+${distinct.length - 4}`;
}
