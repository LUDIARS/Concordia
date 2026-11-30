import type { Database } from "better-sqlite3";
import type { Message } from "discord.js";
import { answerDiscussionQuestions } from "../team-discussion-conversation/answer-question.js";
import { readDiscussionNotionSummary } from "../team-discussion-conversation/answer-notion.js";
import { discussionAnswerRepository } from "../team-discussion-conversation/answer-repository.js";
import { DISCUSSION_NOTION_PAGES_KEY, discussionNotionPage } from "../team-discussion-conversation/answer-settings.js";
import type { RunClaudeOptions } from "../rules/claude-runner.js";
import { humanDiscussionOwner } from "./team-discussion.js";

export function discordDiscussionAnswers(input: {
  db: Database;
  guildId: string;
  ownsTeam: (teamId: string) => boolean;
  getConfig: (key: string) => string | null;
  run: (prompt: string, options: RunClaudeOptions) => Promise<{ ok: boolean; stdout: string; stderr: string }>;
  warn: (message: string) => void;
  now?: () => number;
}) {
  const worker = answerDiscussionQuestions({
    repo: discussionAnswerRepository(input.db),
    pageForTeam: teamId => discussionNotionPage(input.getConfig(DISCUSSION_NOTION_PAGES_KEY), teamId),
    readNotion: (page, signal) => readDiscussionNotionSummary(page,
      (prompt, options) => input.run(prompt, { ...options, signal, recordPrompt: false })),
    run: input.run,
    owns: post => input.ownsTeam(post.teamId),
    warn: input.warn,
    ...(input.now ? { now: input.now } : {}),
  });
  return {
    async receive(message: Message): Promise<void> {
      if (message.guildId !== input.guildId || message.editedTimestamp !== null) return;
      const teamId = humanDiscussionOwner(input.db, message);
      if (!teamId) return;
      const post = { id: message.id, channelId: message.channelId, teamId, text: message.content,
        mentionsBot: message.mentions.users.some(user => user.bot) };
      await worker.receive(post, {
        recheck: async () => {
          const current = await message.channel.messages.fetch({ message: post.id, force: true });
          return current.channelId === post.channelId && current.guildId === input.guildId
            && current.editedTimestamp === null && current.content === post.text
            && humanDiscussionOwner(input.db, current) === teamId;
        },
        reply: async content => (await message.reply({ content, allowedMentions: { parse: [], repliedUser: false },
          nonce: post.id, enforceNonce: true, failIfNotExists: true, flags: "SuppressEmbeds" })).id,
      });
    },
    stop: worker.stop,
  };
}
