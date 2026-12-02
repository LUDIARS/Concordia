import { expect, it, vi } from "vitest";
import type { BuddyReply } from "./buddy-policy.js";
import type { DeskAdmission, VoicePorts } from "./ports.js";
import { VoiceService } from "./service.js";

const CLIENT = "voice-client";
const ID = "a3cee002-8e56-43ff-be4a-40567ec42a04";
const NEXT = "a3cee002-8e56-43ff-be4a-40567ec42a05";

function fixture() {
  const current = { enabled: true, wakePhrases: ["Cc"], confirmMs: 5000, followupMs: 30_000 };
  let time = 1000;
  const ports = {
    now: () => time,
    settings: () => current,
    costBlocked: vi.fn(() => false),
    sttConfigured: () => true,
    sttAvailable: async () => true,
    ttsAvailable: async () => false,
    transcribe: vi.fn(async () => "Cc、依頼"),
    speak: vi.fn(async () => undefined),
    context: vi.fn(() => ({ recentRequests: [], openCardCount: 0, openCardSummaries: [], projects: [{ code: "Cc", name: "Concordia" }] })),
    reply: vi.fn(async (): Promise<BuddyReply> => ({ say: "依頼します。", action: "propose_request", request: { body: "作業", project: "Cc" } })),
    submit: vi.fn(async (_key: string): Promise<DeskAdmission> => ({ kind: "accepted", id: "desk-id" })),
    findAccepted: vi.fn(async (_key: string): Promise<string | null> => null),
  } satisfies VoicePorts;
  const service = new VoiceService(ports);
  return { current, ports, service, at: (value: number) => { time = value; },
    utterance: (id = ID, bytes = new Uint8Array([1, 2])) => service.utterance(CLIENT, id, bytes) };
}

it("discards ungated audio and transcription without exposing either to downstream ports", async () => {
  const { ports, utterance } = fixture();
  const bytes = new Uint8Array([1, 2]);
  ports.transcribe.mockResolvedValueOnce("この会話は保存しない");
  expect(await utterance(ID, bytes)).toEqual({ state: "ignored" });
  expect(Array.from(bytes)).toEqual([0, 0]);
  expect(ports.context).not.toHaveBeenCalled();
  expect(ports.reply).not.toHaveBeenCalled();
  expect(ports.speak).not.toHaveBeenCalled();
});

it("returns a reason with empty wake settings, cost blocked, or failed STT", async () => {
  const { current, ports, utterance } = fixture();
  current.wakePhrases = [];
  expect(await utterance()).toMatchObject({ state: "unavailable", say: expect.stringContaining("合図") });
  current.wakePhrases = ["Cc"];
  ports.costBlocked.mockReturnValueOnce(true);
  expect(await utterance()).toMatchObject({ state: "unavailable", say: expect.stringContaining("上限") });
  expect(ports.transcribe).not.toHaveBeenCalled();
  ports.transcribe.mockRejectedValueOnce(new Error("private upstream error"));
  expect(await utterance()).toMatchObject({ state: "unavailable", say: "聞き取りのサービスが止まっています。" });
  expect(ports.reply).not.toHaveBeenCalled();
});

it("opens a follow-up for the wake alone and requires the wake again after the window", async () => {
  const { ports, utterance, at } = fixture();
  ports.transcribe.mockResolvedValueOnce("Cc！");
  expect(await utterance()).toMatchObject({ state: "listening" });
  ports.transcribe.mockResolvedValueOnce("状況は？");
  ports.reply.mockResolvedValueOnce({ action: "none", say: "確認待ちです。" });
  expect(await utterance(NEXT)).toMatchObject({ state: "answered" });
  at(31_000);
  ports.transcribe.mockResolvedValueOnce("状況は？");
  expect(await utterance()).toEqual({ state: "ignored" });
});

it("prevents an early or foreign confirmation and submits the same proposal just once", async () => {
  const { ports, service, utterance, at } = fixture();
  expect(await utterance()).toMatchObject({ state: "proposed", proposal: { id: ID, confirm_at: 6000 } });
  expect(await service.confirm(CLIENT, ID)).toMatchObject({ state: "unknown" });
  expect(ports.submit).not.toHaveBeenCalled();
  at(6000);
  expect(await service.confirm("another-client", ID)).toMatchObject({ state: "expired" });
  expect(await service.confirm(CLIENT, ID)).toMatchObject({ state: "submitted", request_id: "desk-id" });
  expect(await service.confirm(CLIENT, ID)).toMatchObject({ state: "submitted", request_id: "desk-id" });
  expect(ports.submit).toHaveBeenCalledExactlyOnceWith(`web:voice-${ID}`, { body: "作業", project: "Cc" });
});

it("revokes the old proposal before transcribing another utterance in the confirmation window", async () => {
  const { ports, service, utterance, at } = fixture();
  await utterance();
  ports.transcribe.mockResolvedValueOnce("やめて。");
  expect(await utterance(NEXT)).toMatchObject({ state: "answered", say: "やめました。" });
  at(6000);
  expect(await service.confirm(CLIENT, ID)).toMatchObject({ state: "cancelled" });
  expect(ports.submit).not.toHaveBeenCalled();
});

it("reconciles an unknown submission using only the original key", async () => {
  const { ports, service, utterance, at } = fixture();
  await utterance();
  at(6000);
  ports.submit.mockRejectedValueOnce(new Error("outcome unknown"));
  expect(await service.confirm(CLIENT, ID)).toMatchObject({ state: "unknown", say: expect.stringContaining("確かめて") });
  ports.findAccepted.mockResolvedValueOnce("desk-id");
  expect(await service.confirm(CLIENT, ID)).toMatchObject({ state: "submitted", request_id: "desk-id" });
  expect(ports.findAccepted.mock.calls).toEqual([[`web:voice-${ID}`], [`web:voice-${ID}`]]);
  expect(ports.submit).toHaveBeenCalledTimes(1);
});
