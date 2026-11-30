import { setTimeout as sleep } from "node:timers/promises";
import type { DiscussionRunner } from "./conversation.js";
import { composeDiscussionAnswer } from "./answer-policy.js";
import { discussionAnswerPrompt, discussionQuestionPrompt } from "./answer-prompts.js";
import type { DiscussionQuestionPost, discussionAnswerRepository } from "./answer-repository.js";
import { parseDiscussionQuestion } from "./question-policy.js";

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
  const active = new Map<string, Promise<void>>();
  const options = { conversationOnly: true, recordPrompt: false, signal: abort.signal, timeoutMs: 45_000 } as const;

  async function evaluate(post: DiscussionQuestionPost, page: string, recovered: boolean, delivery: {
    recheck: () => Promise<boolean>;
    reply: (text: string) => Promise<string>;
  }): Promise<void> {
    const stillEligible = () => !abort.signal.aborted && input.owns(post) && input.pageForTeam(post.teamId) === page;
    const warn = (stage: string) => input.warn(`team discussion Notion reply ${stage} failed for message ${post.id}`);
    let stage = "classification";
    try {
      const result = await input.run(discussionQuestionPrompt(post.text, post.mentionsBot), options);
      if (!stillEligible()) return;
      const question = parseDiscussionQuestion(result.stdout, result.ok);
      if (question === null) { warn(stage); return; }
      if (question === "none") return;

      stage = "Notion read";
      const material = await input.readNotion(page, abort.signal);
      if (!stillEligible()) return;
      if (!material.trim()) { warn(stage); return; }
      stage = "generation";
      const generated = await input.run(discussionAnswerPrompt(post.text, material, question), options);
      if (!stillEligible()) return;
      const answer = generated.ok ? composeDiscussionAnswer(generated.stdout, material, question) : null;
      if (!answer) { warn(stage); return; }

      while (stillEligible()) {
        stage = "send cooldown";
        const delay = input.repo.sendDelay(post.channelId, now());
        if (recovered && delay > 0) {
          await sleep(delay, undefined, { signal: abort.signal });
          continue;
        }
        stage = "source verification";
        if (!await delivery.recheck() || !stillEligible()) return;
        stage = "send reservation";
        if (!input.repo.beginSend(post, now())) {
          if (recovered && input.repo.sendDelay(post.channelId, now()) > 0) continue;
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

  function receive(post: DiscussionQuestionPost, delivery: Parameters<typeof evaluate>[3], recovered = false): Promise<void> {
    if (abort.signal.aborted || !post.text.trim() || !input.owns(post)) return Promise.resolve();
    const page = input.pageForTeam(post.teamId);
    if (!page) return Promise.resolve();
    if (!recovered && (active.has(post.channelId) || input.repo.sendDelay(post.channelId, now()) > 0)) return Promise.resolve();
    if (!input.repo.reserve(post)) return Promise.resolve();
    const work = evaluate(post, page, recovered, delivery).finally(() => active.delete(post.channelId));
    active.set(post.channelId, work);
    return work;
  }

  return {
    receive,
    async recover(post: DiscussionQuestionPost, delivery: Parameters<typeof receive>[1]): Promise<void> {
      let inFlight = active.get(post.channelId);
      while (inFlight && !abort.signal.aborted) {
        await inFlight;
        inFlight = active.get(post.channelId);
      }
      await receive(post, delivery, true);
    },
    async stop(): Promise<void> {
      abort.abort();
      await Promise.all(active.values());
    },
  };
}
