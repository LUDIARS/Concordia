import type { VoiceSpeech } from "./voiceApi.js";

export type PlaybackMode = "VOICEVOX" | "ブラウザ";

export class VoiceSpeaker {
  private stopCurrent: (() => void) | null = null;
  private version = 0;

  stop(): void {
    this.version++;
    this.stopCurrent?.();
  }

  async play(message: VoiceSpeech, mode: (value: PlaybackMode) => void): Promise<boolean> {
    if (!message.say) return false;
    const version = this.version;
    if (message.audio_wav_base64) {
      mode("VOICEVOX");
      const audio = new Audio(`data:audio/wav;base64,${message.audio_wav_base64}`);
      const played = await this.complete(done => {
        audio.onended = () => done(true);
        audio.onerror = () => done(false);
        void audio.play().catch(() => done(false));
        return () => {
          audio.onended = null;
          audio.onerror = null;
          audio.pause();
        };
      });
      if (played || version !== this.version) return played;
    }
    if (!("speechSynthesis" in window) || typeof SpeechSynthesisUtterance === "undefined") return false;
    mode("ブラウザ");
    const speech = new SpeechSynthesisUtterance(message.say);
    speech.lang = "ja-JP";
    return this.complete(done => {
      speech.onend = () => done(true);
      speech.onerror = () => done(false);
      window.speechSynthesis.speak(speech);
      return ok => {
        speech.onend = null;
        speech.onerror = null;
        if (!ok) window.speechSynthesis.cancel();
      };
    });
  }

  private complete(start: (done: (ok: boolean) => void) => (ok: boolean) => void): Promise<boolean> {
    return new Promise(resolve => {
      let cleanup: ((ok: boolean) => void) | undefined;
      let settled = false;
      const done = (ok: boolean) => {
        if (settled) return;
        settled = true;
        clearTimeout(timer);
        cleanup?.(ok);
        this.stopCurrent = null;
        resolve(ok);
      };
      const timer = setTimeout(() => done(false), 25_000);
      this.stopCurrent = () => done(false);
      try {
        cleanup = start(done);
      } catch {
        done(false);
      }
    });
  }
}
