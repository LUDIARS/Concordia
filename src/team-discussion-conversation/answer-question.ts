import { setTimeout as sleep } from "node:timers/promises";
import type { DiscussionRunner } from "./conversation.js";
import { composeDiscussionAnswer, type DiscussionMaterial } from "./answer-policy.js";
import { discussionAnswerPrompt, discussionQuestionPrompt } from "./answer-prompts.js";
import { planDiscussionReply } from "./answer-reaction-policy.js";
import type { DiscussionQuestionPost, discussionAnswerRepository } from "./answer-repository.js";
import type { DiscussionNotionSources } from "./answer-settings.js";
import { parseDiscussionQuestion } from "./question-policy.js";

interface DiscussionAnswerDelivery {
  react: (emoji: string) => Promise<void>;
  recheck: () => Promise<boolean>;
  reply: (text: string) => Promise<string>;
}

export function answerDiscussionQuestions(input: {
  repo: ReturnType<typeof discussionAnswerRepository>;
  sourcesForTeam: (teamId: string) => DiscussionNotionSources | null;
  readNotion: (sources: DiscussionNotionSources, question: string, signal: AbortSignal, stillEligible: () => boolean) => Promise<DiscussionMaterial[]>;
  readLocal: (sources: DiscussionNotionSources, question: string) => Promise<DiscussionMaterial[]>;
  run: DiscussionRunner;
  owns: (post: DiscussionQuestionPost) => boolean;
  warn: (message: string) => void;
  now?: () => number;
}) {
  const abort = new AbortController();
  const now = input.now ?? Date.now;
  const channelTails = new Map<string, Promise<unknown>>();
  const options = { conversationOnly: true, recordPrompt: false, signal: abort.signal, timeoutMs: 45_000 } as const;

  async function evaluate(
    post: DiscussionQuestionPost, sources: DiscussionNotionSources, delivery: DiscussionAnswerDelivery, previous: Promise<unknown> | undefined,
  ): Promise<void> {
    const sourceKey = JSON.stringify(sources);
    const stillEligible = () => !abort.signal.aborted && input.owns(post)
      && JSON.stringify(input.sourcesForTeam(post.teamId)) === sourceKey;
    const warn = (stage: string) => input.warn(`team discussion Notion reply ${stage} failed for message ${post.id}`);
    let stage = "classification";
    try {
      const result = await input.run(discussionQuestionPrompt(post.text, post.mentionsBot), options);
      if (!stillEligible()) return;
      const question = parseDiscussionQuestion(result.stdout, result.ok);
      const planned = planDiscussionReply(question);
      if (!planned) {
        if (question === null) warn(stage);
        return;
      }
      stage = "Notion read";
      const notion = await input.readNotion(sources, post.text, abort.signal, stillEligible);
      if (!stillEligible()) return;
      let local: DiscussionMaterial[] = [];
      if (sources.localNotionRootPageIds.length || sources.includeKnowledgeFlow) {
        try {
          local = await input.readLocal(sources, post.text);
        } catch {
          warn("local knowledge read");
        }
      }
      const material = [...notion, ...local];
      stage = "generation";
      const generated = await input.run(discussionAnswerPrompt(post.text, material, planned.audience), options);
      if (!stillEligible()) return;
      if (!generated.ok) { warn(stage); return; }
      const answer = composeDiscussionAnswer(generated.stdout, material, planned.audience);
      if (answer.kind === "invalid") { warn(stage); return; }
      if (answer.kind !== "reply") return;
      try {
        await delivery.react(planned.emoji);
      } catch {
        warn("reaction");
      }

      await previous;
      while (stillEligible()) {
        stage = "send cooldown";
        const delay = await input.repo.sendDelay(post.channelId, now());
        if (delay > 0) {
          await sleep(delay, undefined, { signal: abort.signal });
          continue;
        }
        stage = "source verification";
        if (!await delivery.recheck() || !stillEligible()) return;
        stage = "send reservation";
        if (!await input.repo.beginSend(post, now())) {
          if (await input.repo.sendDelay(post.channelId, now()) > 0) continue;
          return;
        }
        stage = "delivery or receipt (outcome unknown)";
        await input.repo.confirm(post.id, await delivery.reply(answer.content));
        return;
      }
    } catch {
      if (!abort.signal.aborted || stage.startsWith("delivery")) warn(stage);
    }
  }

  function receive(post: DiscussionQuestionPost, delivery: DiscussionAnswerDelivery): Promise<void> {
    if (abort.signal.aborted || !post.text.trim() || !input.owns(post)) return Promise.resolve();
    const sources = input.sourcesForTeam(post.teamId);
    if (!sources) return Promise.resolve();
    // 受け取った順に同じチャンネルの列へ並べる (予約の書き込みを待つ間に後の投稿が先に並ばないよう、 列は同期で作る)。
    const previous = channelTails.get(post.channelId);
    const work = input.repo.reserve(post).then((reserved) => reserved ? evaluate(post, sources, delivery, previous) : undefined);
    // A post that needs no reply can finish before earlier sends. Keep the earlier tail in the chain.
    const tail = Promise.allSettled([previous, work]).then(() => {
      if (channelTails.get(post.channelId) === tail) channelTails.delete(post.channelId);
    });
    channelTails.set(post.channelId, tail);
    return work;
  }

  return {
    receive,
    async stop(): Promise<void> {
      abort.abort();
      await Promise.all(channelTails.values());
    },
  };
}
