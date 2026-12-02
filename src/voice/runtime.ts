import type { SettingsStore } from "../admin/settings-store.js";
import type Database from "better-sqlite3";
import type { VoiceApiDeps } from "../api/voice.js";
import type { ControlCardsService } from "../control-cards/service.js";
import type { DeskService } from "../desk/service.js";
import { runVoiceBuddy } from "./buddy-port.js";
import { findVoiceRequest, submitVoiceRequest } from "./desk-admission.js";
import { readBuddyContext } from "./desk-context.js";
import { createVoiceNoticeReader } from "./notice-reader.js";
import { VoiceService } from "./service.js";
import { readVoiceSettings } from "./settings.js";
import { createWhisperPort } from "./stt-port.js";
import { createVoicevoxPort } from "./tts-port.js";

export function createVoiceRuntime(
  db: Database.Database, store: SettingsStore, desk: DeskService, cards: ControlCardsService,
  costBlocked: () => boolean, sttUrl: string | undefined,
): VoiceApiDeps {
  const stt = createWhisperPort(sttUrl);
  const tts = createVoicevoxPort();
  const service = new VoiceService({
    now: Date.now, settings: () => readVoiceSettings(store), costBlocked, sttConfigured: () => stt.configured,
    sttAvailable: stt.available, ttsAvailable: tts.available, transcribe: stt.transcribe, speak: tts.speak,
    context: () => readBuddyContext(desk, cards.list("open", 500)), reply: runVoiceBuddy,
    submit: (key, request) => submitVoiceRequest(desk, key, request),
    findAccepted: key => findVoiceRequest(desk, key),
  });
  return { service, notices: createVoiceNoticeReader(db, desk, cards) };
}
