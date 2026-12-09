import type { Database } from "better-sqlite3";
import type { Message } from "discord.js";
import type { DbQueryable } from "../db/port/types.js";
import { readDiscussionLocalMaterial } from "../team-discussion-conversation/answer-local.js";
import { answerDiscussionQuestions } from "../team-discussion-conversation/answer-question.js";
import { readDiscussionNotionMaterial } from "../team-discussion-conversation/answer-notion.js";
import { isRecentDiscussionPost } from "../team-discussion-conversation/answer-recovery-policy.js";
import { discussionAnswerRepository } from "../team-discussion-conversation/answer-repository.js";
import { DISCUSSION_NOTION_PAGES_KEY, discussionNotionSources } from "../team-discussion-conversation/answer-settings.js";
import type { RunClaudeOptions } from "../rules/claude-runner.js";
import { humanDiscussionOwner } from "./team-discussion.js";

export function discordDiscussionAnswers(input: {
  db: Database;
  /** 知識のキャッシュ (Notion の写し・知識の流れ) を読む口。 */
  dbPort: DbQueryable;
  guildId: string;
  ownsTeam: (teamId: string) => boolean;
  getConfig: (key: string) => string | null;
  run: (prompt: string, options: RunClaudeOptions) => Promise<{ ok: boolean; stdout: string; stderr: string }>;
  warn: (message: string) => void;
  now?: () => number;
}) {
  const now = input.now ?? Date.now;
  let stopped = false;
  const sourcesForTeam = (teamId: string) => discussionNotionSources(input.getConfig(DISCUSSION_NOTION_PAGES_KEY), teamId);
  const worker = answerDiscussionQuestions({
    repo: discussionAnswerRepository(input.dbPort),
    sourcesForTeam,
    readLocal: async (sources, question) => readDiscussionLocalMaterial(input.dbPort, question, sources),
    readNotion: (sources, question, signal, stillEligible) => readDiscussionNotionMaterial(sources, question,
      async (prompt, options) => {
        if (!stillEligible()) throw new Error("Discussion Notion sources changed");
        return input.run(prompt, { ...options, signal, recordPrompt: false });
      }),
    run: input.run,
    owns: post => input.ownsTeam(post.teamId),
    warn: input.warn,
    now,
  });

  async function receive(message: Message, recoveredTeam?: string): Promise<void> {
    const revision = message.editedTimestamp;
    if (stopped || message.guildId !== input.guildId || (recoveredTeam === undefined && revision !== null)) return;
    const teamId = humanDiscussionOwner(input.db, message);
    if (!teamId || (recoveredTeam !== undefined && teamId !== recoveredTeam)) return;
    const post = { id: message.id, channelId: message.channelId, teamId, text: message.content,
      mentionsBot: message.mentions.users.some(user => user.bot) };
    await worker.receive(post, {
      react: async emoji => { await message.react(emoji); },
      recheck: async () => {
        const current = await message.channel.messages.fetch({ message: post.id, force: true });
        return !stopped && current.channelId === post.channelId && current.guildId === input.guildId
          && current.editedTimestamp === revision && current.content === post.text
          && humanDiscussionOwner(input.db, current) === teamId;
      },
      reply: async content => (await message.reply({ content, allowedMentions: { parse: [], repliedUser: false },
        nonce: post.id, enforceNonce: true, failIfNotExists: true, flags: "SuppressEmbeds" })).id,
    });
  }

  return {
    receive,
    async recover(teamId: string, messages: readonly Message[]): Promise<void> {
      if (stopped || !input.ownsTeam(teamId) || !sourcesForTeam(teamId)) return;
      const recoveredAt = now();
      const recent = messages.filter(message => isRecentDiscussionPost(message.createdTimestamp, recoveredAt));
      recent.sort((a, b) => a.createdTimestamp - b.createdTimestamp);
      await Promise.all(recent.map(message => receive(message, teamId)));
    },
    stop(): Promise<void> {
      stopped = true;
      return worker.stop();
    },
  };
}
