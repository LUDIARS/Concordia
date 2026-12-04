---
type: feature
title: "Io の耳と口 — Cc の画面からイオと声で話す (io-voice モジュール)"
id: CC-VOICE
service: concordia
domain: voice-buddy
status: draft
related:
  - feature/module-manifest.md
  - feature/request-desk.md
  - ux/product.md
updated: 2026-12-03
---

# Io の耳と口 (io-voice モジュール)

> 所属ドメイン: [`voice-buddy`](../domains/voice-buddy.domain.json)。

2026-12-03 neco 指示 (原文):「Ioによるアバター実装を行う。Histrioかなにかで人格パターンを持たせてバディとして機能させる。
Ioで一旦実装し、Ccのモジュールでマイクの入出力とIoの呼びかけに対する応答を行う」

頭脳は Io が持つ (Io `spec/feature/avatar.md` §4・§6、`spec/feature/io.md`)。Cc はマイクとスピーカーを持つ画面と、
その中継だけを担う。2026-12-02 版の Cc 内の音声バディ (STT・合図の判定・LLM・確認窓・受付・知らせ) は Io と二重になるため撤去した。

## 価値・シナリオ

| ID | 内容 |
|---|---|
| UX-CC-W14 (draft) | 手が離せないときも、Cc の画面を開いた端末に話しかけるだけでイオと話して依頼でき、受付・完了・判断待ちを声で知れる |

シナリオ CC-VOICE-S1: `/voice` で「聞き取り開始」→「イオ」→ 画面の顔が「聞いています」→ Io が返した声を画面が再生する。
シナリオ CC-VOICE-S2: Io が依頼を提案すると、画面は確認中の依頼と「やめる」を出す。声の「やめて」でも取り消せる。受付は Io が行う。
シナリオ CC-VOICE-S3: Io が不通・device モード・モジュール OFF のときは、画面に理由を出し、話せるように見せない。

## 構成

```
[ブラウザ /voice]
  getUserMedia → 音量 VAD → 16kHz mono WAV
  → Cc POST /v1/io/utterances        ──▶ Io POST /v1/buddy/utterances
  ← Cc GET  /v1/io/events (SSE)      ◀── Io WS   /v1/buddy/events   (avatar / speech)
  → Cc POST /v1/io/speech/:id/played ──▶ Io POST /v1/buddy/speech/:id/played
```

| ファイル | 役割 |
|---|---|
| `src/io-voice/config.ts` | モードと宛先の検査 (純関数) |
| `src/io-voice/event-policy.ts` | Io の配信から画面へ渡す形を選ぶ (純関数) |
| `src/io-voice/relay.ts` | Io への HTTP / WebSocket adapter |
| `src/io-voice/runtime.ts` | モジュールの組み立て |
| `src/api/io-voice.ts` | `/v1/io/*` の HTTP 面 |
| `src/api/voice-access.ts` | 入口の境界判定 |
| `web/src/pages/Voice.tsx`、`web/src/pages/voice/AvatarFace.tsx` | 画面とイオの顔 |
| `web/src/pages/voice/useIoVoice.ts`、`web/src/pages/voice/ioApi.ts` | 画面の状態と `/v1/io/*` の呼び出し |
| `web/src/pages/voice/microphone.ts`、`web/src/pages/voice/wav.ts`、`web/src/pages/voice/speaker.ts` | マイクの切り出し、WAV 化、再生 |

- ブラウザと Cc の間は SSE にする。Cc の既存 `/ws` は他のパスの upgrade を断るため、WebSocket の口を足さない。
- ブラウザ 1 接続ごとに Io への WebSocket を 1 本開く。Io は購読者の有無で「声の入口がある」と判断する。

## 不変条件

| ID | 内容 | 実装 |
|---|---|---|
| CC-VOICE-INV-01 | 判断は Io が持つ。Cc は呼びかけの判定・LLM 呼び出し・依頼窓口への受付をしない | `src/io-voice/relay.ts` |
| CC-VOICE-INV-02 | 音声と本文を保存もログもしない | `src/api/io-voice.ts` / `src/io-voice/relay.ts` |
| CC-VOICE-INV-03 | API は loopback の直接接続か既存の Web SSO を通った利用者だけ。公開の指令ブリッジには出さない | `src/api/voice-access.ts` |
| CC-VOICE-INV-04 | Io の配信は avatar / speech の形に合うものだけ画面へ渡す。宛先は loopback の http だけ | `src/io-voice/event-policy.ts` / `src/io-voice/config.ts` |
| CC-VOICE-INV-05 | モジュールが OFF (既定) なら `/v1/io/*` を mount しない (404) | `src/io-voice/runtime.ts` / `src/api/register-core.ts` |

## API

| 入口 | 内容 |
|---|---|
| `POST /v1/io/utterances` | `audio/wav` と `x-io-utterance-id` (UUID)、2 MiB まで。Io の応答 (202) をそのまま返す |
| `POST /v1/io/speech/:id/played` | 再生し終えた報告。Io の応答をそのまま返す |
| `POST /v1/io/proposals/:id/cancel` | 確認中の依頼の取り消し |
| `GET /v1/io/status` | Io の `/v1/status` |
| `GET /v1/io/events` | SSE。event は `avatar` か `speech` |

宛先が無い・不正なら 503 `io_unconfigured`、不通なら 502 `io_unreachable`。旧 `/v1/voice/*` は廃止した (404)。

## 設定

| env | 既定 | 意味 |
|---|---|---|
| `CONCORDIA_IO_VOICE_MODE` | off | `embedded` で有効 |
| `IO_URL` | (Excubitor が Io の `provides` から注入) | Io の宛先 |

本番の catalog (`excubitor.catalog.yaml` の `concordia`) では `CONCORDIA_IO_VOICE_MODE: embedded` にしている (2026-12-04)。

旧設定 `voice.*` と `LUDELLUS_STT_URL` は使わない。DB に残った値は読まれない。

## 画面 `/voice`

聞き取り開始・停止、マイク音量、イオの顔と状態、呼びかけの名前、人柄の出所、確認中の依頼と「やめる」。
再生中はマイクの音を送らない。鳴らせなかった読み上げは played を報告せず、Io は依頼を出さない。

## 復旧

- `CONCORDIA_IO_VOICE_MODE=off` にして Cc を再起動すると、中継がすべて止まる。
- Cc は状態を持たないので、再起動後は画面が繋ぎ直すだけでよい。確認中の提案は Io 側の規則に従う。

## テスト

- `src/io-voice/io-voice.test.ts` — モード、宛先の検査、配信の選別、中継の失敗の写し方、runtime の組み立て。
- `src/api/io-voice.test.ts` — 入力検証、サイズ上限、SSE、境界。
- `web/src/pages/Voice.test.tsx` — 状態表示、取り消し、device モード。

実機 (マイク・スピーカー) の確認は人が行う。自動テストで代替したと書かない。
