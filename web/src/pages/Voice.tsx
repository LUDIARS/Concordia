import { AVATAR_LABEL, AvatarFace } from "./voice/AvatarFace.js";
import { useIoVoice } from "./voice/useIoVoice.js";

/** イオ (Io の音声 AI バディ) と、この端末のマイクとスピーカーで話す画面。 */
export function Voice() {
  const voice = useIoVoice();
  const remote = voice.status?.audio_source === "remote";
  const state = voice.reason
    ?? (!voice.status ? "イオに接続中"
      : !remote ? "イオは自分のマイクとスピーカーで動いています (この画面では話せません)"
      : voice.started && !voice.connected ? "イオに再接続中"
      : voice.avatar ? AVATAR_LABEL[voice.avatar] : "待機");

  return (
    <div className="mx-auto max-w-xl space-y-6">
      <h1 className="text-xl font-semibold">イオ</h1>
      <section className="flex flex-col items-center gap-4 rounded-lg border border-border bg-surface p-4">
        <AvatarFace state={voice.avatar} />
        <p role="status" className="font-medium">{state}</p>
        <div className="flex flex-wrap items-center gap-3">
          <button type="button" className="rounded-md border border-border px-3 py-2 disabled:opacity-50"
            disabled={voice.starting || (!voice.started && !remote)}
            onClick={() => voice.started ? voice.stop() : void voice.start()}>
            {voice.started ? "聞き取り停止" : "聞き取り開始"}
          </button>
          <label className="flex items-center gap-2 text-sm">
            マイク音量 <meter min={0} max={1} value={voice.volume} />
          </label>
        </div>
        {!!voice.status?.wake_names.length && <p className="text-sm">呼びかけ　{voice.status.wake_names.join("、")}</p>}
        {voice.status && (
          <p className="text-sm">
            人柄　{voice.status.persona.source === "histrio" ? "Histrio の人格" : "既定の口調"}
          </p>
        )}
      </section>
      {voice.proposal && (
        <section aria-label="確認中の依頼" className="space-y-3 rounded-lg border border-border p-4">
          <h2 className="font-medium">確認中の依頼</h2>
          <p className="text-sm">イオが読み上げた依頼を出そうとしています。</p>
          <button type="button" className="rounded-md border border-border px-3 py-2" onClick={() => void voice.cancel()}>
            やめる
          </button>
        </section>
      )}
    </div>
  );
}
