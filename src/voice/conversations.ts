import type { VoiceTurn } from "./ports.js";

interface Conversation {
  until: number;
  retainUntil: number;
  history: VoiceTurn[];
  active: boolean;
  proposalId?: string;
}

const MAX_CONVERSATIONS = 64;

export class VoiceConversations {
  private readonly byClient = new Map<string, Conversation>();

  begin(client: string, now: number): Conversation | null {
    for (const [key, conversation] of this.byClient) {
      if (conversation.active || conversation.until > now) continue;
      if (conversation.retainUntil <= now) this.byClient.delete(key);
      else conversation.history = [];
    }
    const current = this.byClient.get(client);
    if (current?.active) return null;
    if (!current && this.byClient.size >= MAX_CONVERSATIONS) return null;
    const conversation = current ?? { until: 0, retainUntil: 0, history: [], active: false };
    conversation.active = true;
    this.byClient.set(client, conversation);
    return conversation;
  }

  busy(client: string): boolean {
    return this.byClient.get(client)?.active ?? false;
  }
}
