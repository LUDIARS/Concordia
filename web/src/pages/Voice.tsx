import { useVoiceSession } from "./voice/useVoiceSession.js";

export function Voice() {
  const voice = useVoiceSession();
  const state = voice.reason ?? (voice.connecting ? "Cc に接続中" : voice.proposal
    ? voice.seconds === null ? "確認の案内を読み上げ中" : voice.seconds > 0 ? `確認中 ${voice.seconds} 秒` : "依頼の受付を確認中"
    : voice.started ? voice.phase : "待機");

  return (
    <div className="mx-auto max-w-xl space-y-6">
      <h1 className="text-xl font-semibold">音声バディ</h1>
      <section className="space-y-3 rounded-lg border border-border bg-surface p-4">
        <p role="status" className="font-medium">{state}</p>
        <div className="flex flex-wrap items-center gap-3">
          <button type="button" className="rounded-md border border-border px-3 py-2 disabled:opacity-50"
            disabled={voice.starting || (!voice.started && !voice.status?.enabled)}
            onClick={() => voice.started ? voice.stop() : void voice.start()}>
            {voice.started ? "聞き取り停止" : "聞き取り開始"}
          </button>
          <label className="flex items-center gap-2 text-sm">
            マイク音量 <meter min={0} max={1} value={voice.volume} />
          </label>
        </div>
        {!!voice.status?.wake_phrases.length && <p className="text-sm">合図の言葉　{voice.status.wake_phrases.join("、")}</p>}
        <p className="text-sm">読み上げ　{voice.mode}</p>
      </section>
      {voice.proposal && (
        <section aria-label="確認中の提案" className="space-y-3 rounded-lg border border-border p-4">
          <h2 className="font-medium">確認中の提案</h2>
          <p className="text-sm">{voice.proposal.project}</p>
          <p className="whitespace-pre-wrap break-words">{voice.proposal.body}</p>
          <button type="button" className="rounded-md border border-border px-3 py-2" onClick={() => void voice.cancel()}>
            やめる
          </button>
        </section>
      )}
      {voice.history.length > 0 && (
        <section className="space-y-2">
          <h2 className="font-medium">直近のやり取り</h2>
          <ol className="space-y-2 text-sm">
            {voice.history.map((line, index) => <li key={index} className="break-words">{line}</li>)}
          </ol>
        </section>
      )}
    </div>
  );
}
