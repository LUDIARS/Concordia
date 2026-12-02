---
type: feature
title: "音声バディ — 常時接続スピーカーから声で Cc に依頼する"
id: CC-VOICE
service: concordia
domain: voice-buddy
status: draft
related:
  - feature/request-desk.md
  - feature/cost-observability.md
  - ux/product.md
updated: 2026-12-02
---

# 音声バディ (Cc)

> 所属ドメイン: [`voice-buddy`](../domains/voice-buddy.domain.json)。Actio `actio:0283526e-b588-41a3-931c-ed31326b001a`。

2026-12-02 neco 指示 (原文):「スピーカーを常時接続するので、Alexaみたいに何かをトリガーにして指示をCcに対して発行できるようにする」
「IvはObsoleteなので使いません。Ccが聞けば済むことなので移植してきて終わりです」「音声だけのAIバディ動かしておくか」→ 方式は AI バディ方式 (聞き返し・確認をしてから依頼窓口へ出す)。

Imperativus は使わない。Iv から持ってくるのは「ブラウザでマイクを拾い、発話の区切りで STT に送る」流れの考え方だけで、
コード (WebRTC/mediasoup/gRPC/Python STT) は移植しない。STT は既存のローカル whisper.cpp サーバ (`ludellus-stt`) を HTTP で呼ぶ。

## 価値・シナリオ

| ID | 内容 |
|---|---|
| UX-CC-W14 (新設、draft) | 手が離せないときも、常時つないだスピーカーに話しかけるだけで Cc に依頼でき、受付・完了・判断待ちを声で知れる。聞き間違いで余計な作業が始まらず、合図の言葉が無い会話は AI にも記録にも渡らない |
| UX-CC-W2 (既存) | 声の依頼も依頼窓口の受付キーで 1 回だけ受け付け、Web/Discord と同じ流れで追える |

シナリオ CC-VOICE-S1: 人が「<合図の言葉>、Cc の依頼窓口の一覧画面に件数を出して」と話す → バディが「Concordia の依頼窓口の画面に件数を出す依頼を出します。やめるなら 5 秒以内に『やめて』と言ってください」と読み上げる →
5 秒何も言わなければ依頼窓口へ受付 (受付キー `web:voice-<utterance_id>`) → 「受け付けました」→ 依頼が終わる・判断待ちカードが開くと短く読み上げる。
シナリオ CC-VOICE-S2: 「<合図の言葉>、今なにが動いてる?」→ バディが依頼窓口と判断待ちの現状を 2〜3 文で答える (依頼は出さない)。
シナリオ CC-VOICE-S3: 指示があいまい (対象プロジェクトが一意に決まらない等) → バディが聞き返す。続けての返事は合図の言葉なしで受け付ける (会話の続きの窓 30 秒)。

## 構成

```
[ブラウザ /voice (常時開く・スピーカー付き PC)]
  getUserMedia → 音量 VAD で発話を切り出す → 16kHz mono WAV
  → POST /v1/voice/utterances {utterance_id, audio_wav_base64}
  ← {say, audio?(wav base64), state}  → 再生 (VOICEVOX 音声 or ブラウザ読み上げ)
  GET /v1/voice/notices?after=<cursor> (15 秒ごと) → 読み上げ
[Cc]
  api/voice.ts (adapter: HTTP)
   → voice/service.ts (use case)
       → voice/stt-port.ts       whisper.cpp /inference (LUDELLUS_STT_URL、Excubitor topology が注入)
       → voice/wake-policy.ts    合図の言葉・会話の続きの窓 (純関数)
       → voice/buddy-port.ts     runClaude conversationOnly (構造化 JSON 出力)
       → voice/confirm-policy.ts 送信前の確認窓 (純関数)
       → desk/service.ts         依頼窓口への受付 (既存 use case、受付キー web:voice-<utterance_id>)
       → voice/tts-port.ts       VOICEVOX (設定時のみ)
   voice/notices.ts             声の依頼の状態変化・判断待ちカードから知らせを組み立てる (読み取りのみ)
```

- 聞き取りはブラウザで行う (Node にマイク入力の依存を増やさない。スピーカーをつないだ PC・タブレットのどれでも使える)。
  マイクの許可は secure context が要るので、loopback (`http://127.0.0.1:<Cc>/voice`) か既存の Web SSO 越しの https で開く。
- Cc の既存 HTTP 層 (Hono) に route を足す。新しいサーバは立てない。

## 業務用語と状態の所有者

| 用語 | 意味 | 正本 |
|---|---|---|
| 発話 (utterance) | VAD で切り出した 1 区切りの音声。`utterance_id` はブラウザが発行する UUID | ブラウザ (音声は Cc に保存しない) |
| 合図の言葉 (wake phrase) | 発話の先頭にあれば会話を始める言葉。複数登録可 | 設定 `voice.wake_phrases` (Cc settings) |
| 会話 (conversation) | 合図から始まり、最後の発話から 30 秒で閉じるやり取り | Cc プロセス内メモリ (再起動で破棄) |
| 依頼の提案 (proposal) | バディが依頼窓口へ出そうとしている本文と対象。確認窓の間だけ存在 | Cc プロセス内メモリ |
| 声の依頼 | 依頼窓口が `web:voice-` 受付キーで受け付けた依頼 | `desk_requests` (request-desk ドメイン) |
| 知らせ (notice) | 声の依頼の受付・終了・判断待ちの短文 | 依頼窓口と管制カードから都度組み立てる (保存しない) |

## 不変条件

| ID | 内容 | 実装 |
|---|---|---|
| CC-VOICE-INV-01 | 合図の言葉で始まらない発話は、会話の続きの窓の外なら文字起こしを捨てる。LLM に送らず、DB・ログ・応答に本文を残さない (ログは utterance_id・時刻・判定結果だけ) | `voice/wake-policy.ts` / `voice/service.ts` |
| CC-VOICE-INV-02 | 音声データは STT へ渡したら破棄し、保存しない | `voice/service.ts` / `voice/stt-port.ts` |
| CC-VOICE-INV-03 | 依頼窓口への受付は提案の確認窓 (既定 5 秒) を過ぎ、その間に取り消しが無いときだけ 1 回行う。受付キーは提案を作った発話の `web:voice-<utterance_id>`。同じ提案の再送は同じ依頼を返す (CC-V5-INV-01 を継承) | `voice/confirm-policy.ts` / `voice/service.ts` |
| CC-VOICE-INV-04 | 受付が結果不明 (例外・タイムアウト) なら「確かめています」と言い、同じ受付キーで照合する。別のキーで出し直さない | `voice/service.ts` |
| CC-VOICE-INV-05 | コスト上限中・`voice.enabled=false`・STT 不通では LLM を呼ばない。理由を声で返す (無言にしない) | `voice/service.ts` |
| CC-VOICE-INV-06 | API は loopback / 既存の Web SSO の範囲 (CC-V5-INV-06 と同じ境界)。公開の指令ブリッジには出さない | `api/voice.ts` |
| CC-VOICE-INV-07 | バディ (LLM) は道具を持たない conversationOnly 呼び出し。出力は `{say, action: none|propose_request|cancel, request?{body, project?}}` の JSON だけを受け付け、壊れた出力は依頼にしない | `voice/buddy-port.ts` / `voice/buddy-policy.ts` |
| CC-VOICE-INV-08 | 知らせは同じ依頼・同じ状態を 2 度読まない (cursor はブラウザが持ち、サーバは状態変化の時刻で返す) | `voice/notices.ts` |

## 会話の流れ (純関数で判定)

1. STT の文字起こしを正規化 (空白・句読点・全半角) する。
2. `wake-policy`: 会話が開いていなければ、先頭が合図の言葉か判定し、合図の言葉を取り除いた残りを指示文にする。残りが空なら「はい、どうぞ」と返して会話を開く。会話が開いていれば (最後の発話から 30 秒以内) 合図なしで続ける。
3. 確認窓の間に「やめて / キャンセル / 違う」等の取り消し語が来たら提案を捨てて「やめました」。それ以外の発話は提案を捨てて新しい指示として扱う (古い提案を黙って送らない)。
4. バディへ渡すもの: 直近の会話 (最大 6 往復)、依頼窓口の最近の依頼 (題・状態の要約)、開いている判断待ちカードの件数と要点、登録プロジェクトの正式名と略称の一覧。
5. `action=propose_request` なら提案を作り、`say` の後に「やめるなら 5 秒以内に『やめて』と言ってください」を付ける。確認窓が過ぎたらブラウザが `POST /v1/voice/proposals/:id/confirm` を呼び、サーバは期限経過と取り消し無しを確かめてから依頼窓口へ受付する (タイマーはサーバに持たない: Cc 再起動で提案が消えても依頼は出ない側に倒れる)。
6. 応答文は 120 文字までに切る。TTS が設定されていれば WAV を返し、無ければ `say` だけを返してブラウザの読み上げを使う (どちらを使っているかを画面に出す)。

## 設定

| キー | 既定 | 意味 |
|---|---|---|
| `voice.enabled` | false | 声の受付を有効にする |
| `voice.wake_phrases` | (人が決める) | 合図の言葉。空なら有効にできない |
| `voice.confirm_window_ms` | 5000 | 送信前の確認窓 |
| `voice.followup_window_ms` | 30000 | 会話の続きの窓 |
| `voice.model` | 共有ライブラリの既定 (`sonnet` 相当) | バディのモデル |
| `voice.voicevox_url` / `voice.voicevox_speaker` | 未設定 | 設定時だけ VOICEVOX で合成 |

STT の宛先は Excubitor topology が注入する `LUDELLUS_STT_URL` (`ludellus-stt`、catalog は Ludellus 所有)。未注入・不通なら画面と声で「聞き取りのサービスが止まっています」と返す。

## API

- `POST /v1/voice/utterances` `{utterance_id, audio_wav_base64}` (最大 30 秒・2 MiB) → `{state: ignored|listening|answered|proposed|unavailable, say?, audio_wav_base64?, proposal?{id, body, project, confirm_at}}`。`ignored` は本文を返さない。
- `POST /v1/voice/proposals/:id/confirm` → `{state: submitted|cancelled|expired|unknown, request_id?, say}`。
- `POST /v1/voice/proposals/:id/cancel` (画面のボタン用)。
- `GET /v1/voice/notices?after=<ms>` → `{notices:[{at, request_id, kind: accepted|finished|launch_failed|card_opened, say}], cursor}`。
- `GET /v1/voice/status` → 有効/無効、STT・TTS の到達、合図の言葉の一覧。

`/voice` はページごとの ID を `X-Voice-Client` に付け、会話と提案を同じページに結び付ける。ブラウザは提案の案内を読み上げ終えた時点から設定の確認時間を数える。案内の再生に失敗した提案は取り消す。

## 画面 `/voice`

「聞き取り開始」ボタン (ブラウザの制約で初回はクリックが要る)、マイクの音量、状態 (待機 / 会話中 / 確認中 N 秒 / 止まっている理由)、直近の会話 (画面にだけ出す。保存しない)、確認中の提案と「やめる」ボタン、読み上げ方式の表示。

## 復旧

- `voice.enabled=false` で新しい受付は止まる。受け付け済みの声の依頼は依頼窓口の流れのまま。
- Cc 再起動で会話と確認中の提案は消える (依頼は出ない)。ブラウザは `/v1/voice/status` が戻るまで「Cc に繋がりません」と表示し、再接続後に聞き取りを再開する。

## 依頼窓口 (request-desk) への変更

- 変更しない。`desk_requests.origin` は `CHECK (origin IN ('web','discord'))` なので、声の依頼は `/voice` 画面 (Web 面) からの受付として
  `DeskService.submit` を `requestKey = web:voice-<utterance_id>`・`requester = "voice-buddy"` で呼ぶ (既存の Web 受付キーの形 `^web:[A-Za-z0-9_-]{8,100}$` に収まる)。
  声の依頼かどうかは受付キーの頭 `web:voice-` で見分ける (`voice/voice-request-key.ts`)。migration は足さない。

## テスト

- `src/voice/wake-policy.test.ts` — 合図の言葉の判定 (表記ゆれ・句読点・先頭以外は不一致・続きの窓)。
- `src/voice/confirm-policy.test.ts` — 期限前の confirm 拒否、取り消し後、期限後の 1 回だけ受付。
- `src/voice/buddy-policy.test.ts` — LLM 出力の検証 (壊れた JSON・未知の action・本文の上限)。
- `src/voice/service.test.ts` — 合図なし発話で LLM を呼ばない・本文をログに残さない、コスト上限中、STT 不通、受付の結果不明時の照合。
- `src/voice/notices.test.ts` — 同じ状態を 2 度返さない。
- `src/api/voice.test.ts` — 入力検証・サイズ上限・loopback 境界。
- `src/voice/voice-request-key.test.ts` — 受付キーの形 (既存の Web 受付キーに収まる) と声の依頼の見分け。
- `web/src/pages/Voice.test.tsx` — 状態表示と取り消しボタン。

実機 (マイク・スピーカー) の確認は人が行う。自動テストで実機評価を代替したと書かない。
