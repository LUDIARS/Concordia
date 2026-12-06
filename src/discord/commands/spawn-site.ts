/**
 * `/spawn site:` — 起動先の拠点を指定して、その拠点の Cc にセッションを起動させる
 * (2026-10-07 neco 指示「spawnコマンドにspawnする拠点を設定できるように」)。
 *
 * 拠点は Bot トークンを持たないので、 拠点のセッションの発言と人の返信は本社の Session フォーラムの投稿で中継する
 * (spec/feature/federation-link.md §本社からのセッション起動)。 Session フォーラムの投稿内で実行したらその投稿、
 * それ以外は Session フォーラムに投稿を立てる (2026-10-11 neco「スレッドではなく、フォーラムでやり取りしてほしい」)。
 * フォーラムが無い構成 (forum mode off) だけ受付返信からスレッドを作る。 本社では起動しない。
 */
import { ActionRowBuilder, ComponentType, StringSelectMenuBuilder, type MessageComponentInteraction } from "discord.js";
import type { DiscordCommandSpec } from "../command-port.js";
import type { SpawnSitePort } from "../spawn-site-port.js";
import { siteSpawnFailureMessage } from "../spawn-site-port.js";
import type { RemoteSpawnOptions } from "../../federation/remote-session-payload.js";
import { markSiteTitle } from "../../federation/forum-site-routing.js";

export { siteSpawnFailureMessage } from "../spawn-site-port.js";

/**
 * `/spawn` の返信先。 通常はスラッシュコマンド、 起動先を選んだ後はその選択の interaction。
 * 両者が共通に持つ返信・チャンネル情報だけを使う。
 */
export type SpawnResponder = Pick<Parameters<DiscordCommandSpec["execute"]>[0],
  "reply" | "deferReply" | "editReply" | "fetchReply" | "channel" | "channelId" | "guildId" | "user">;

/** 選択画面で「本社で起動」を表す値 (拠点 ID の規則 [a-z0-9-] と重ならない)。 */
export const HQ_SPAWN_TARGET = "__hq__";
const TARGET_CHOICE_TIMEOUT_MS = 120_000;

/** 起動先の決め方 (2026-10-07 neco 指示: タグ / プロジェクトの担当拠点で自動 / 決まらなければ選択 UI)。 */
export type SpawnTargetDecision =
  | { kind: "hq" }
  | { kind: "site"; site: string; via: "explicit" | "project" }
  | { kind: "choose"; candidates: Array<{ siteId: string; name: string }> };

export function decideSpawnTarget(input: {
  site?: string;
  project?: string;
  task?: string;
  sitesForProject?: (project: string) => Array<{ siteId: string; name: string }>;
}): SpawnTargetDecision {
  if (input.site) return { kind: "site", site: input.site, via: "explicit" };
  // Memoria task の完了連携は本社でしか持たないので、 task 付きは自動で拠点へ渡さない。
  if (!input.project || input.task || !input.sitesForProject) return { kind: "hq" };
  const candidates = input.sitesForProject(input.project);
  if (candidates.length === 0) return { kind: "hq" };
  if (candidates.length === 1) return { kind: "site", site: candidates[0]!.siteId, via: "project" };
  return { kind: "choose", candidates };
}

/** 起動先の選択肢 (担当拠点 + 本社)。 */
export function spawnTargetMenu(customId: string, project: string, candidates: Array<{ siteId: string; name: string }>) {
  const menu = new StringSelectMenuBuilder()
    .setCustomId(customId)
    .setPlaceholder("起動先を選んでください")
    .addOptions(
      ...candidates.slice(0, 24).map((site) => ({ label: site.name.slice(0, 100), value: site.siteId, description: `拠点 ${site.siteId}`.slice(0, 100) })),
      { label: "本社", value: HQ_SPAWN_TARGET, description: "本社の Cc で起動する" },
    );
  return {
    content: `\`${project}\` は複数の拠点が担当しています。起動先を選んでください。`,
    components: [new ActionRowBuilder<StringSelectMenuBuilder>().addComponents(menu)],
  };
}

/**
 * 起動先を選んでもらう。 選ばれたらその選択の interaction (以後の返信先) と起動先を返す。
 * 時間切れ・別の人の操作では起動しない。
 */
export async function chooseSpawnTarget(
  interaction: Parameters<DiscordCommandSpec["execute"]>[0],
  project: string,
  candidates: Array<{ siteId: string; name: string }>,
  log: { info(message: string): void; warn(message: string): void },
): Promise<{ interaction: MessageComponentInteraction; target: string } | null> {
  const customId = `spawn-target:${interaction.id}`;
  const prompt = await interaction.reply({ ...spawnTargetMenu(customId, project, candidates), ephemeral: true, fetchReply: true });
  try {
    const component = await prompt.awaitMessageComponent({
      componentType: ComponentType.StringSelect,
      filter: (candidate) => candidate.customId === customId && candidate.user.id === interaction.user.id,
      time: TARGET_CHOICE_TIMEOUT_MS,
    });
    const target = component.values[0] ?? HQ_SPAWN_TARGET;
    const label = target === HQ_SPAWN_TARGET ? "本社" : candidates.find((site) => site.siteId === target)?.name ?? target;
    await interaction.editReply({ content: `起動先: ${label}`, components: [] });
    log.info(`spawn command target chosen project=${project} target=${target}`);
    return { interaction: component, target };
  } catch {
    log.info(`spawn command target choice timed out project=${project}`);
    await interaction.editReply({ content: "起動先が選ばれなかったため、起動しませんでした。", components: [] }).catch(() => undefined);
    return null;
  }
}

export interface SiteSpawnFields {
  provider?: "claude" | "codex" | "gemini";
  template?: string;
  inject: boolean;
  prompt?: string;
  model?: string;
  effort?: string;
  project?: string;
  branch?: string;
  cwd?: string;
}

const EFFORTS = new Set(["low", "medium", "high", "xhigh", "max"]);
const THREAD_NAME_MAX = 90;

/** 拠点へ渡す題名・本文・起動条件。 題名は prompt の 1 行目、 無ければ起動条件から作る。 */
export function buildSiteSpawnRequest(fields: SiteSpawnFields): { title: string; body: string; options: RemoteSpawnOptions } {
  const firstLine = fields.prompt?.split(/\r?\n/).map((line) => line.trim()).find(Boolean);
  const title = firstLine ?? ([fields.template ?? fields.provider, fields.project].filter(Boolean).join(" ") || "spawn");
  const options: RemoteSpawnOptions = {
    ...(fields.provider ? { provider: fields.provider } : {}),
    ...(fields.template ? { template: fields.template, inject_prompt: fields.inject } : {}),
    ...(fields.model ? { model: fields.model } : {}),
    ...(fields.effort && EFFORTS.has(fields.effort) ? { effort: fields.effort as NonNullable<RemoteSpawnOptions["effort"]> } : {}),
    ...(fields.project ? { project: fields.project } : {}),
    ...(fields.branch ? { branch: fields.branch } : {}),
  };
  return { title, body: fields.prompt ?? "", options };
}

/**
 * 起動条件の不足。 本社は拠点の作業ディレクトリを指定できない (SPEC-FED-SITE-WORKSPACES)。 作業場所は
 * 拠点の許可リストのキーを `project` で名指しし、 拠点が自分の許可リストから場所を選ぶ。
 */
export function siteSpawnInputError(fields: SiteSpawnFields): string | null {
  if (!fields.provider && !fields.template) return "provider か template のどちらかを指定してください。";
  if (fields.cwd) {
    return "拠点で起動するときは `cwd` を指定できません。作業場所は拠点の許可リストのキーを `project` で指定してください。";
  }
  return null;
}


/** Discord 側の手順: スレッドを用意して拠点へ渡し、 結果を受付返信に書く。 */
/** 拠点の印を付けられるスレッド (discord.js の ThreadChannel のうち使う部分)。 */
interface RenamableThread {
  id: string;
  name?: string;
  setName?: (name: string) => Promise<unknown>;
}

/** 拠点とのやり取りに使う本社の Session フォーラム。 */
export interface SiteSpawnForum {
  forumId: string;
  /** 投稿を立てる。 Bot が立てた投稿は forum 起動 (executeForumSpawn) の対象外なので本社では起動しない。 */
  openPost(input: { title: string; content: string }): Promise<RenamableThread>;
}

const STARTER_BODY_MAX = 1700;

/** フォーラム投稿の最初の本文。 依頼者と依頼内容を残す (拠点へは spawn payload で別に渡る)。 */
export function siteForumStarter(input: { siteLabel: string; userId: string; body: string }): string {
  const body = Array.from(input.body.trim());
  const shown = body.length > STARTER_BODY_MAX ? `${body.slice(0, STARTER_BODY_MAX).join("")}…` : body.join("");
  const head = `<@${input.userId}> の依頼で拠点「${input.siteLabel}」にセッションの起動を依頼します。`;
  return shown ? `${head}\n\n${shown}` : head;
}

function isPostOfForum(channel: SpawnResponder["channel"], forumId: string): boolean {
  if (!channel?.isThread()) return false;
  return (channel as { parentId?: string | null }).parentId === forumId;
}

/**
 * 拠点へ渡したスレッドのタイトルに拠点の印 (`[M]` など) を付ける (2026-10-10 neco 指示)。
 * 改名の失敗で起動の依頼は取り消さない (依頼は送信済み)。
 */
async function markSiteThread(
  thread: RenamableThread | null, siteName: string, log: { warn(message: string): void },
): Promise<void> {
  if (!thread?.setName || typeof thread.name !== "string") return;
  const name = markSiteTitle(thread.name, siteName);
  if (name === thread.name) return;
  try {
    await thread.setName(name);
  } catch (error) {
    log.warn(`spawn command site title mark failed channel=${thread.id}: ${(error as Error).message}`);
  }
}

export async function executeSiteSpawn(
  interaction: SpawnResponder,
  port: SpawnSitePort,
  site: string,
  fields: SiteSpawnFields,
  log: { info(message: string): void; warn(message: string): void },
  forum?: SiteSpawnForum,
): Promise<void> {
  const inputError = siteSpawnInputError(fields);
  if (inputError) {
    await interaction.reply({ content: inputError, ephemeral: true });
    return;
  }
  if (!interaction.guildId) {
    await interaction.reply({ content: "拠点での起動はサーバー内でだけ使えます。", ephemeral: true });
    return;
  }
  // 投稿を作る前に、 起動先と操作した人 (拠点の持ち主か) を確かめる。 断る依頼のスレッドを残さない。
  const checked = port.check?.({ site, authorId: interaction.user.id });
  if (checked && !checked.ok) {
    log.warn(`spawn command site check failed site=${site} reason=${checked.reason}`);
    await interaction.reply({ content: `spawn failed: ${siteSpawnFailureMessage(checked.reason)}`, ephemeral: true });
    return;
  }
  const request = buildSiteSpawnRequest(fields);
  await interaction.deferReply({ ephemeral: false });
  let channelId = interaction.channelId;
  let thread: RenamableThread | null = null;
  if (forum) {
    if (isPostOfForum(interaction.channel, forum.forumId)) {
      thread = interaction.channel as RenamableThread;
    } else {
      try {
        thread = await forum.openPost({
          title: Array.from(request.title).slice(0, THREAD_NAME_MAX).join(""),
          content: siteForumStarter({ siteLabel: site, userId: interaction.user.id, body: request.body }),
        });
      } catch (error) {
        log.warn(`spawn command site forum post failed site=${site} forum=${forum.forumId}: ${(error as Error).message}`);
        await interaction.editReply({ content: "spawn failed: Session フォーラムに投稿を作れなかったため、拠点へ起動を渡していません。" });
        return;
      }
      channelId = thread.id;
    }
  } else if (interaction.channel?.isThread()) {
    thread = interaction.channel as RenamableThread;
  }
  if (!thread) {
    // 拠点の発言と返信をこのチャンネルに流さないよう、 受付返信からスレッドを作る。
    await interaction.editReply({ content: `拠点「${site}」での起動を準備しています…` });
    const reply = await interaction.fetchReply();
    thread = await reply.startThread({ name: Array.from(request.title).slice(0, THREAD_NAME_MAX).join("") });
    channelId = thread.id;
  }
  const routed = port.route({
    site, guildId: interaction.guildId, channelId, authorId: interaction.user.id,
    title: request.title, body: request.body, options: request.options,
  });
  if (!routed.ok) {
    log.warn(`spawn command site route failed site=${site} reason=${routed.reason} channel=${channelId}`);
    await interaction.editReply({ content: `spawn failed: ${siteSpawnFailureMessage(routed.reason)}` });
    return;
  }
  log.info(`spawn command routed to site site=${routed.siteId} channel=${channelId}`);
  await markSiteThread(thread, routed.siteName, log);
  await interaction.editReply({
    content: `拠点「${routed.siteName}」の Cc にセッションの起動を依頼しました。起動結果と発言は <#${channelId}> に届き、そこへの返信は拠点のセッションに届きます。`,
  });
}
