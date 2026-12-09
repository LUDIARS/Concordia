import type {
  ChannelDirectory,
  ChannelDirectoryMetaKind,
  ChannelDirectoryQuestionRow,
} from "../api/sessions/deps.js";
import {
  parsePendingQuestionOptions,
  type DiscordConfigRepo,
  type DiscordPendingQuestionRow,
  type DiscordPendingQuestionsRepo,
  type DiscordSessionChannelsRepo,
} from "../db/discord-repo.js";

const META_CHANNEL_KINDS: ChannelDirectoryMetaKind[] = ["chitchat", "consultation", "houkoku", "system", "genius"];

export interface DiscordChannelDirectoryDeps {
  pendingQuestions: DiscordPendingQuestionsRepo;
  sessionChannels: DiscordSessionChannelsRepo;
  config: DiscordConfigRepo;
}

export function makeDiscordChannelDirectory(deps: DiscordChannelDirectoryDeps): ChannelDirectory {
  const toQuestion = (row: DiscordPendingQuestionRow | null): ChannelDirectoryQuestionRow | null => {
    if (!row) return null;
    return {
      id: row.id,
      kind: row.kind ?? "question",
      provider_request_id: row.provider_request_id ?? null,
      session_id: row.session_id,
      question: row.question,
      options: parsePendingQuestionOptions(row.options_json),
      answered_at: row.answered_at,
      closed_at: row.closed_at,
      answer_index: row.answer_index,
      answer_text: row.answer_text,
      parent_session_id: row.parent_session_id,
      escalated_at: row.escalated_at,
      multi_select: row.multi_select === 1,
      ts: row.ts,
    };
  };

  return {
    async findSessionChannel(sessionId) {
      const row = await deps.sessionChannels.findBySessionId(sessionId);
      return row ? { channel_id: row.channel_id, status: row.status } : null;
    },
    listMetaChannels() {
      const cfg = deps.config.all();
      const meta: Record<ChannelDirectoryMetaKind, string | null> = {
        chitchat: null,
        consultation: null,
        houkoku: null,
        system: null,
        genius: null,
      };
      for (const kind of META_CHANNEL_KINDS) {
        meta[kind] = cfg[`${kind}_channel_id`] ?? null;
      }
      return meta;
    },
    async insert(input) {
      return toQuestion(await deps.pendingQuestions.insert(input))!;
    },
    async markEscalated(id) {
      return await deps.pendingQuestions.markEscalated(id);
    },
    async listStaleParentRelayed(olderThanTs, limit) {
      return (await deps.pendingQuestions.listStaleParentRelayed(olderThanTs, limit)).map((row) => toQuestion(row)!);
    },
    async findById(id) {
      return toQuestion(await deps.pendingQuestions.findById(id));
    },
    async findByProviderRequest(sessionId, requestId) {
      return toQuestion(await deps.pendingQuestions.findByProviderRequest(sessionId, requestId));
    },
    async findUnansweredByQuestion(sessionId, question) {
      return toQuestion(await deps.pendingQuestions.findUnansweredByQuestion(sessionId, question));
    },
    async findRecentlyAnsweredByQuestion(sessionId, question, sinceTs) {
      return toQuestion(await deps.pendingQuestions.findRecentlyAnsweredByQuestion(sessionId, question, sinceTs));
    },
    async markAnswered(id, answerIndex, answerText) {
      await deps.pendingQuestions.markAnswered(id, answerIndex, answerText);
    },
    async markAnsweredMulti(id, answerIndices, answerText) {
      await deps.pendingQuestions.markAnsweredMulti(id, answerIndices, answerText);
    },
    async markAnsweredOther(id, answerText) {
      await deps.pendingQuestions.markAnsweredOther(id, answerText);
    },
    async markResolvedLocally(id) {
      await deps.pendingQuestions.markResolvedLocally(id);
    },
  };
}
