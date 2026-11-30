import { setTimeout as sleep } from "node:timers/promises";
import type { DiscussionRunner } from "./conversation.js";
import { composeDiscussionAnswer } from "./answer-policy.js";
import { discussionAnswerPrompt, discussionQuestionPrompt } from "./answer-prompts.js";
import { planDiscussionReply } from "./answer-reaction-policy.js";
import type { DiscussionQuestionPost, discussionAnswerRepository } from "./answer-repository.js";
import { parseDiscussionQuestion } from "./question-policy.js";

interface DiscussionAnswerDelivery {
  react: (emoji: string) => Promise<void>;
  recheck: () => Promise<boolean>;
  reply: (text: string) => Promise<string>;
}

export function answerDiscussionQuestions(input: {
  repo: ReturnType<typeof discussionAnswerRepository>;
  pageForTeam: (teamId: string) => string | null;
  readNotion: (page: string, signal: AbortSignal) => Promise<string>;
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
    post: DiscussionQuestionPost, page: string, delivery: DiscussionAnswerDelivery, previous: Promise<unknown> | undefined,
  ): Promise<void> {
    const stillEligible = () => !abort.signal.aborted && input.owns(post) && input.pageForTeam(post.teamId) === page;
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
      try {
        await delivery.react(planned.emoji);
      } catch {
        warn("reaction");
      }
      if (!stillEligible()) return;

      stage = "Notion read";
      const material = await input.readNotion(page, abort.signal);
      if (!stillEligible()) return;
      if (!material.trim()) { warn(stage); return; }
      stage = "generation";
      const generated = await input.run(discussionAnswerPrompt(post.text, material, planned.audience), options);
      if (!stillEligible()) return;
      const answer = generated.ok ? composeDiscussionAnswer(generated.stdout, material, planned.audience) : null;
      if (!answer) { warn(stage); return; }

      await previous;
      while (stillEligible()) {
        stage = "send cooldown";
        const delay = input.repo.sendDelay(post.channelId, now());
        if (delay > 0) {
          await sleep(delay, undefined, { signal: abort.signal });
          continue;
        }
        stage = "source verification";
        if (!await delivery.recheck() || !stillEligible()) return;
        stage = "send reservation";
        if (!input.repo.beginSend(post, now())) {
          if (input.repo.sendDelay(post.channelId, now()) > 0) continue;
          return;
        }
        stage = "delivery or receipt (outcome unknown)";
        input.repo.confirm(post.id, await delivery.reply(answer));
        return;
      }
    } catch {
      if (!abort.signal.aborted || stage.startsWith("delivery")) warn(stage);
    }
  }

  function receive(post: DiscussionQuestionPost, delivery: DiscussionAnswerDelivery): Promise<void> {
    if (abort.signal.aborted || !post.text.trim() || !input.owns(post)) return Promise.resolve();
    const page = input.pageForTeam(post.teamId);
    if (!page) return Promise.resolve();
    if (!input.repo.reserve(post)) return Promise.resolve();
    const previous = channelTails.get(post.channelId);
    const work = evaluate(post, page, delivery, previous);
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
