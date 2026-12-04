import { useCallback, useEffect, useRef, useState } from "react";
import { usePolling } from "../control/usePolling.js";
import { cancelProposal, ioStatus, openIoEvents, reportPlayed, sendUtterance, type AvatarState } from "./ioApi.js";
import { openVoiceMicrophone } from "./microphone.js";
import { VoiceSpeaker } from "./speaker.js";

const POLL_MS = 15_000;

/**
 * /voice 画面の耳と口。判断はすべてイオが行い、ここはマイクの音を渡し、届いた声を鳴らすだけ。
 * 鳴らし終えたら played を返す。イオはそこから確認の時間を数える。
 */
export function useIoVoice() {
  const status = usePolling(ioStatus, POLL_MS);
  const [started, setStarted] = useState(false);
  const [starting, setStarting] = useState(false);
  const [volume, setVolume] = useState(0);
  const [avatar, setAvatar] = useState<AvatarState | null>(null);
  const [connected, setConnected] = useState(false);
  const [problem, setProblem] = useState<string | null>(null);
  const speaker = useRef(new VoiceSpeaker());
  const closeMic = useRef<(() => void) | null>(null);
  const closeEvents = useRef<(() => void) | null>(null);
  const playing = useRef(0);
  // 停止のたびに進める。開き終わる前に停止したマイクを残さないため。
  const session = useRef(0);

  const stop = useCallback(() => {
    session.current++;
    closeMic.current?.();
    closeMic.current = null;
    closeEvents.current?.();
    closeEvents.current = null;
    speaker.current.stop();
    playing.current = 0;
    setStarted(false);
    setConnected(false);
    setVolume(0);
  }, []);

  useEffect(() => stop, [stop]);

  const start = useCallback(async () => {
    if (started || starting) return;
    setStarting(true);
    setProblem(null);
    const current = session.current;
    try {
      closeEvents.current = openIoEvents({
        avatar: event => setAvatar(event.state),
        speech: event => {
          playing.current++;
          void speaker.current.play(event.wav).then(async ok => {
            // 鳴らせなかった声は報告しない。イオは確認窓を開かずに見送る。
            if (ok) await reportPlayed(event.id).catch(() => undefined);
          }).finally(() => { playing.current = Math.max(0, playing.current - 1); });
        },
        connection: open => setConnected(open),
      });
      const close = await openVoiceMicrophone({
        // 自分の声を拾って送らない。
        muted: () => playing.current > 0,
        volume: setVolume,
        speech: () => undefined,
        utterance: wav => void sendUtterance(wav).catch(() => setProblem("イオに声を届けられませんでした。")),
        ended: () => {
          setProblem("マイクが切れました。");
          stop();
        },
      });
      if (current !== session.current) {
        close();
        return;
      }
      closeMic.current = close;
      setStarted(true);
    } catch (error) {
      if (current !== session.current) return;
      stop();
      setProblem(error instanceof Error ? error.message : "聞き取りを始められませんでした。");
    } finally {
      setStarting(false);
    }
  }, [started, starting, stop]);

  const cancel = useCallback(async () => {
    const id = status.data?.proposal_id;
    if (!id) return;
    await cancelProposal(id).catch(() => setProblem("取り消しを届けられませんでした。"));
    status.reload();
  }, [status]);

  // 確認中になったら、取り消しに使う提案 ID を読み直す。
  const shown = avatar ?? status.data?.avatar ?? null;
  useEffect(() => {
    if (shown === "confirming") status.reload();
    // status.reload は毎回同じ働きなので依存に入れない
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [shown]);

  return {
    start, stop, cancel, started, starting, volume, connected,
    avatar: shown,
    status: status.data,
    reason: problem ?? (status.error ? "イオに繋がりません。" : null),
    proposal: shown === "confirming" ? status.data?.proposal_id ?? null : null,
  };
}
