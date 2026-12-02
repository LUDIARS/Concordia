import { shortenSpeech } from "./buddy-policy.js";
import { isCancellation } from "./confirm-policy.js";
import { VoiceConversations } from "./conversations.js";
import type { VoicePorts } from "./ports.js";
import { VoiceProposals, type VoiceProposal } from "./proposals.js";
import type { VoiceSettings } from "./settings.js";
import { wakeUtterance } from "./wake-policy.js";

const STT_UNAVAILABLE = "聞き取りのサービスが止まっています。";

interface VoiceAnswer {
  state: "ignored" | "listening" | "answered" | "proposed" | "unavailable";
  say?: string;
  audio_wav_base64?: string;
  proposal?: VoiceProposal;
}

function disabledReason(settings: VoiceSettings): string | null {
  if (!settings.enabled) return "音声バディの受付が停止しています。";
  if (!settings.wakePhrases.length) return "合図の言葉を設定してください。";
  return null;
}

export class VoiceService {
  private readonly conversations = new VoiceConversations();
  private readonly proposals: VoiceProposals;

  constructor(private readonly ports: VoicePorts) {
    this.proposals = new VoiceProposals(ports);
  }

  async status() {
    const settings = this.ports.settings();
    const unavailable = this.unavailable(settings);
    const [stt, tts] = await Promise.all([
      this.ports.sttConfigured() ? this.ports.sttAvailable() : false,
      this.ports.ttsAvailable(settings),
    ]);
    const reason = unavailable ?? (stt ? null : STT_UNAVAILABLE);
    return {
      enabled: reason === null, stt, tts, wake_phrases: settings.wakePhrases,
      confirm_window_ms: settings.confirmMs, followup_window_ms: settings.followupMs, reason,
    };
  }

  async utterance(client: string, id: string, audio: Uint8Array): Promise<VoiceAnswer> {
    const started = this.ports.now();
    const conversation = this.conversations.begin(client, started);
    if (!conversation) {
      audio.fill(0);
      return { state: "unavailable", say: "聞き取った発話を処理しています。" };
    }
    try {
      const settings = this.ports.settings();
      const previous = conversation.proposalId;
      const wasPending = previous !== undefined && this.proposals.isPending(client, previous);
      // A new microphone utterance must prevent the earlier proposal from leaving while STT is running.
      if (wasPending) {
        this.proposals.cancel(client, previous);
      }
      delete conversation.proposalId;
      const unavailable = this.unavailable(settings);
      if (unavailable) return this.answer("unavailable", unavailable, settings);
      let transcript: string;
      try {
        transcript = await this.ports.transcribe(audio);
      } catch {
        return this.answer("unavailable", STT_UNAVAILABLE, settings);
      } finally {
        audio.fill(0);
      }
      const current = this.ports.settings();
      const changed = this.unavailable(current);
      if (changed) return this.answer("unavailable", changed, current);
      if (wasPending && isCancellation(transcript)) return this.answer("answered", "やめました。", current);
      const followup = started < conversation.until;
      const heard = wakeUtterance(transcript, current.wakePhrases, followup);
      if (heard === null) return { state: "ignored" };
      conversation.until = started + current.followupMs;
      if (wasPending && isCancellation(heard)) return this.answer("answered", "やめました。", current);
      if (!heard) return this.answer("listening", "はい、どうぞ。", current);
      const context = this.ports.context();
      const reply = await this.ports.reply(heard, conversation.history, context, current.model);
      if (!reply) return this.answer("unavailable", "返事を作れませんでした。もう一度話してください。", current);
      const latest = this.ports.settings();
      const blocked = this.unavailable(latest);
      if (blocked) return this.answer("unavailable", blocked, latest);
      if (reply.action !== "propose_request") {
        this.remember(conversation.history, heard, reply.say);
        return this.answer("answered", reply.say, latest);
      }
      const target = reply.request.project?.toLowerCase();
      const projects = target ? context.projects.filter(project =>
        project.code.toLowerCase() === target || project.name.toLowerCase() === target) : [];
      const project = projects.length === 1 ? projects[0] : undefined;
      if (!project) {
        const say = "どのプロジェクトへの依頼ですか？";
        this.remember(conversation.history, heard, say);
        return this.answer("answered", say, latest);
      }
      const instruction = `やめるなら ${latest.confirmMs / 1000} 秒以内に「やめて」と言ってください。`;
      const say = `${shortenSpeech(reply.say, 119 - Array.from(instruction).length)} ${instruction}`;
      const answer = await this.answer("proposed", say, latest);
      const finalSettings = this.ports.settings();
      const stopped = this.unavailable(finalSettings);
      if (stopped) return this.answer("unavailable", stopped, finalSettings);
      const proposal = this.proposals.add(client, id, { body: reply.request.body, project: project.code }, latest.confirmMs);
      if (!proposal) return this.answer("unavailable", "この発話から提案を作れませんでした。", latest);
      this.remember(conversation.history, heard, say);
      conversation.proposalId = id;
      conversation.retainUntil = proposal.confirm_at + 120_000;
      return { ...answer, proposal };
    } catch {
      return { state: "unavailable", say: "音声バディが応答できませんでした。もう一度話してください。" };
    } finally {
      audio.fill(0);
      conversation.active = false;
    }
  }

  async confirm(client: string, id: string) {
    const settings = this.ports.settings();
    const outcome = await this.proposals.confirm(client, id, this.unavailable(settings) === null, this.conversations.busy(client));
    return { ...outcome, ...await this.audio(outcome.say, settings) };
  }

  async cancel(client: string, id: string) {
    const outcome = this.proposals.cancel(client, id);
    return { ...outcome, ...await this.audio(outcome.say, this.ports.settings()) };
  }

  private unavailable(settings: VoiceSettings): string | null {
    return disabledReason(settings)
      ?? (this.ports.costBlocked() ? "費用の上限に達したため、音声受付を停止しています。" : null)
      ?? (this.ports.sttConfigured() ? null : STT_UNAVAILABLE);
  }

  private remember(history: Array<{ heard: string; said: string }>, heard: string, said: string): void {
    history.push({ heard, said });
    if (history.length > 6) history.shift();
  }

  private async audio(say: string, settings: VoiceSettings) {
    const audio_wav_base64 = await this.ports.speak(say, settings);
    return audio_wav_base64 ? { audio_wav_base64 } : {};
  }

  private async answer(state: VoiceAnswer["state"], text: string, settings: VoiceSettings): Promise<VoiceAnswer> {
    const say = shortenSpeech(text);
    return { state, say, ...await this.audio(say, settings) };
  }
}
