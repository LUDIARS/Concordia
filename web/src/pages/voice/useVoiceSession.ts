import { useCallback, useEffect, useRef, useState } from "react";
import { usePolling } from "../control/usePolling.js";
import { openVoiceMicrophone } from "./microphone.js";
import { VoiceSpeaker, type PlaybackMode } from "./speaker.js";
import { sendProposal, sendUtterance, voiceNotices, voiceStatus, type VoiceProposal, type VoiceSpeech } from "./voiceApi.js";

const POLL_MS = 15_000;
const DISCONNECTED = "Cc に繋がりません。";
type Pending = { proposal: VoiceProposal; readyAt: number; retryUntil: number; announcedUnknown: boolean };

export function useVoiceSession() {
  const status = usePolling(voiceStatus, POLL_MS);
  const [started, setStarted] = useState(false);
  const [starting, setStarting] = useState(false);
  const [volume, setVolume] = useState(0);
  const [history, setHistory] = useState<string[]>([]);
  const [proposal, setProposal] = useState<VoiceProposal | null>(null);
  const [seconds, setSeconds] = useState<number | null>(null);
  const [phase, setPhase] = useState("待機");
  const [problem, setProblem] = useState<string | null>(null);
  const [mode, setMode] = useState<PlaybackMode | null>(null);
  const speaker = useRef(new VoiceSpeaker());
  const closeMic = useRef<(() => void) | null>(null);
  const generation = useRef(0);
  const client = useRef<string | null>(null);
  const pending = useRef<Pending | null>(null);
  const speaking = useRef(false);
  const recording = useRef(false);
  const processing = useRef(false);
  const cursor = useRef<number | null>(null);
  const seen = useRef(new Set<string>());
  const queuedNotices = useRef(new Map<string, string>());
  const online = useRef(false);
  const confirmWindow = useRef(5000);
  const followupWindow = useRef(30_000);
  const conversationUntil = useRef(0);
  const announcedProblem = useRef<string | null>(null);
  online.current = !!status.data?.enabled && !status.error;
  confirmWindow.current = status.data?.confirm_window_ms ?? 5000;
  followupWindow.current = status.data?.followup_window_ms ?? 30_000;

  const dropProposal = useCallback(() => {
    const item = pending.current;
    pending.current = null;
    setProposal(null);
    setSeconds(null);
    return item;
  }, []);

  const stopResources = useCallback(() => {
    generation.current++;
    const item = pending.current;
    pending.current = null;
    if (client.current && item) {
      void sendProposal(client.current, item.proposal.id, "cancel").catch(() => undefined);
    }
    closeMic.current?.();
    closeMic.current = null;
    speaker.current.stop();
    recording.current = false;
    processing.current = false;
    speaking.current = false;
    conversationUntil.current = 0;
    announcedProblem.current = null;
    queuedNotices.current.clear();
  }, []);

  useEffect(() => stopResources, [stopResources]);

  function stop() {
    stopResources();
    setStarted(false);
    setStarting(false);
    setVolume(0);
    setProposal(null);
    setSeconds(null);
    setPhase("待機");
  }

  async function start() {
    if (starting || closeMic.current || !online.current) return;
    const version = ++generation.current;
    setStarting(true);
    setProblem(null);
    try {
      const id = crypto.randomUUID();
      client.current = id;
      const dispose = await openVoiceMicrophone({
        muted: () => !online.current || speaking.current || processing.current,
        volume: value => setVolume(value),
        speech: active => { recording.current = active; },
        utterance: wav => { void processUtterance(id, version, wav); },
        ended: () => {
          if (version !== generation.current) return;
          stop();
          setProblem("マイクとの接続が切れました。");
        },
      });
      if (version !== generation.current) {
        dispose();
        return;
      }
      closeMic.current = dispose;
      cursor.current ??= Date.now();
      setStarted(true);
    } catch (error) {
      if (version === generation.current) setProblem(error instanceof Error ? error.message : "マイクを開始できませんでした。");
    } finally {
      if (version === generation.current) setStarting(false);
    }
  }

  async function say(message: VoiceSpeech, version: number): Promise<boolean> {
    if (!message.say || version !== generation.current) return false;
    setHistory(items => [...items.slice(-11), message.say ?? ""]);
    speaking.current = true;
    try {
      return await speaker.current.play(message, setMode);
    } finally {
      if (version === generation.current) speaking.current = false;
    }
  }

  async function processUtterance(id: string, version: number, wav: string) {
    if (!online.current || processing.current || version !== generation.current) return;
    processing.current = true;
    const heardAt = Date.now();
    const previous = pending.current;
    setPhase("聞き取り中");
    setProblem(null);
    try {
      const answer = await sendUtterance(id, wav);
      if (version !== generation.current) {
        if (answer.proposal) void sendProposal(id, answer.proposal.id, "cancel").catch(() => undefined);
        return;
      }
      if (previous && pending.current === previous) dropProposal();
      if (answer.state === "listening" || answer.state === "answered" || answer.state === "proposed") {
        conversationUntil.current = heardAt + followupWindow.current;
      }
      if (answer.proposal) {
        const next = { proposal: answer.proposal, readyAt: Infinity, retryUntil: Infinity, announcedUnknown: false };
        pending.current = next;
        setProposal(next.proposal);
        const played = await say(answer, version);
        if (pending.current !== next) return;
        if (!played) {
          setProblem("確認の音声を再生できなかったため、提案を取り消しました。");
          dropProposal();
          void sendProposal(id, next.proposal.id, "cancel").catch(() => undefined);
          return;
        }
        next.readyAt = Date.now() + confirmWindow.current;
        next.retryUntil = next.readyAt + 90_000;
        setSeconds(Math.ceil(confirmWindow.current / 1000));
      } else {
        if (answer.state === "unavailable") setProblem(answer.say ?? "音声受付を停止しています。");
        await say(answer, version);
        if (version === generation.current) setPhase(answer.state === "listening" || answer.state === "answered" ? "会話中" : "待機");
      }
    } catch {
      if (version !== generation.current) return;
      const item = dropProposal();
      if (item) void sendProposal(id, item.proposal.id, "cancel").catch(() => undefined);
      setProblem(DISCONNECTED);
      status.reload();
    } finally {
      if (version === generation.current) processing.current = false;
    }
  }

  async function cancel() {
    const id = client.current;
    const item = dropProposal();
    if (!item || !id) return;
    const version = generation.current;
    speaker.current.stop();
    processing.current = true;
    try {
      const answer = await sendProposal(id, item.proposal.id, "cancel");
      if (version === generation.current) {
        setPhase("会話中");
        await say(answer, version);
      }
    } catch {
      if (version === generation.current) setProblem(DISCONNECTED);
    } finally {
      if (version === generation.current) processing.current = false;
    }
  }

  const tick = useRef<() => void>(() => undefined);
  tick.current = () => {
    const item = pending.current;
    const id = client.current;
    if (!id || processing.current || speaking.current || recording.current) return;
    if (!online.current) {
      const failure = status.error ? DISCONNECTED : status.data?.reason;
      if (failure && failure !== announcedProblem.current) {
        announcedProblem.current = failure;
        if (item && !status.error) {
          dropProposal();
          void sendProposal(id, item.proposal.id, "cancel").catch(() => undefined);
        }
        void say({ say: failure }, generation.current);
      }
      return;
    }
    announcedProblem.current = null;
    if (!item) {
      if (conversationUntil.current > 0 && Date.now() >= conversationUntil.current) {
        conversationUntil.current = 0;
        setPhase("待機");
      }
      const notice = queuedNotices.current.entries().next().value;
      if (notice) {
        queuedNotices.current.delete(notice[0]);
        if (!seen.current.has(notice[0])) {
          seen.current.add(notice[0]);
          void say({ say: notice[1] }, generation.current);
        }
      }
      return;
    }
    const now = Date.now();
    setSeconds(Number.isFinite(item.readyAt) ? Math.max(0, Math.ceil((item.readyAt - now) / 1000)) : null);
    if (now < item.readyAt) return;
    if (now >= item.retryUntil) {
      dropProposal();
      setProblem("依頼の受付結果を確認できませんでした。依頼窓口で確認してください。");
      return;
    }
    processing.current = true;
    const version = generation.current;
    void sendProposal(id, item.proposal.id, "confirm").then(async answer => {
      if (pending.current !== item || version !== generation.current) return;
      if (answer.state === "unknown") {
        if (!item.announcedUnknown) {
          item.announcedUnknown = true;
          await say(answer, version);
        }
        item.readyAt = Date.now() + 4000;
        return;
      }
      if (answer.request_id) seen.current.add(`${answer.request_id}:accepted`);
      dropProposal();
      setProblem(null);
      setPhase(Date.now() < conversationUntil.current ? "会話中" : "待機");
      await say(answer, version);
    }).catch(() => {
      if (pending.current === item && version === generation.current) {
        item.readyAt = Date.now() + 4000;
        setProblem(DISCONNECTED);
        status.reload();
      }
    }).finally(() => {
      if (version === generation.current) processing.current = false;
    });
  };

  useEffect(() => {
    if (!started) return;
    const timer = setInterval(() => tick.current(), 200);
    return () => clearInterval(timer);
  }, [started]);

  usePolling(async signal => {
    const result = await voiceNotices(cursor.current ?? Date.now(), signal);
    if (signal.aborted) return;
    cursor.current = result.cursor;
    for (const notice of result.notices) {
      if (!seen.current.has(notice.id)) queuedNotices.current.set(notice.id, notice.say);
    }
  }, started && online.current ? POLL_MS : null);

  return {
    start, stop, cancel, started, starting, volume, history, proposal, seconds, phase,
    status: status.data, connecting: !status.data && !status.error,
    reason: status.error ? DISCONNECTED : status.data?.reason ?? problem,
    mode: mode ?? (status.data?.tts ? "VOICEVOX" : "ブラウザ"),
  };
}
