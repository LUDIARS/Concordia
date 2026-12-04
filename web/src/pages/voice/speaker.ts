/** イオの読み上げ (WAV) を 1 つずつ鳴らす。鳴り終わったかどうかを返す。 */
export class VoiceSpeaker {
  private current: HTMLAudioElement | null = null;
  private queue: Promise<unknown> = Promise.resolve();
  private version = 0;

  stop(): void {
    this.version++;
    this.current?.pause();
    this.current = null;
  }

  play(wavBase64: string): Promise<boolean> {
    const version = this.version;
    const next = this.queue.then(() => version === this.version ? this.once(wavBase64) : false);
    this.queue = next.catch(() => undefined);
    return next;
  }

  private once(wavBase64: string): Promise<boolean> {
    return new Promise(resolve => {
      const audio = new Audio(`data:audio/wav;base64,${wavBase64}`);
      this.current = audio;
      let settled = false;
      const done = (ok: boolean) => {
        if (settled) return;
        settled = true;
        clearTimeout(timer);
        audio.onended = null;
        audio.onerror = null;
        if (this.current === audio) this.current = null;
        resolve(ok);
      };
      // 読み上げは最大 2 分。止まったまま待ち続けない。
      const timer = setTimeout(() => { audio.pause(); done(false); }, 120_000);
      audio.onended = () => done(true);
      audio.onerror = () => done(false);
      audio.onpause = () => { if (!audio.ended) done(false); };
      void audio.play().catch(() => done(false));
    });
  }
}
