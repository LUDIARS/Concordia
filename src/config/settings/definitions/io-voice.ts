/**
 * io-voice モジュール (spec/feature/voice-buddy.md §設定) の env 設定。
 *
 * 有効化と宛先は起動時に決まる値なので env だけで指定し、設定画面・API からは変えない。
 *
 * @implements spec/feature/voice-buddy.md §設定
 */

import type { SettingDefinition } from "../types.js";

export const IO_VOICE_SETTINGS: readonly SettingDefinition[] = [
  {
    key: "services.io_voice_mode", section: "services",
    label: "Io の声の中継",
    description: "embedded で /voice 画面と Io への中継 (/v1/io/*) を有効にする。 反映は再起動。",
    kind: "enum", enumValues: ["embedded", "off"], envName: "CONCORDIA_IO_VOICE_MODE", dbKey: null, defaultValue: "off", editable: false,
  },
  {
    key: "services.io_url", section: "services",
    label: "Io の接続先",
    description: "Excubitor が Io の provides から供給する loopback の http URL。",
    kind: "string", envName: "IO_URL", dbKey: null, defaultValue: null, editable: false,
  },
];
