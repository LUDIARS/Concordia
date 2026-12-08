---
type: feature
title: "進捗と状態は Discord に出さない"
service: concordia
domain: chat-platforms
status: draft
updated: 2026-12-08
---

# 進捗と状態は Discord に出さない {#SPEC-DISCORD-PROGRESS-STATUS-SILENCE}

> 所属ドメイン: [`chat-platforms`](../domains/chat-platforms.domain.json)
> プランの保存: [`session-lifecycle`](../domains/session-lifecycle.domain.json)
> セッション画面: [`session-message-webui`](../domains/session-message-webui.domain.json)
> 管制の毎時まとめ: [`control-session`](../domains/control-session.domain.json)

2026-12-08 neco 指示「Ccで進捗と状態をDiscordに投稿しないようにして」。
続けて「質問同様jsonで管理してWebUIに反映。Discordでは表示しない」。

## 価値と不変条件

- `CC-PROGRESS-STATUS-01`: 進捗と状態の読み取り正本はイベント kind `progress_status` の JSON。中身は既存の `metadata.desktop_plan` と作業段階の投影で、`session_task_records` を複製しない。session-logs はそのイベントを読む。
- `CC-PROGRESS-STATUS-02`: その JSON を Discord の投稿にはしない。落とした配達の理由は `progress_status`。部署の出力方針が `on` でも、モニターの更新間隔が正でも、この停止が優先する。
- `CC-PROGRESS-STATUS-03`: 質問、回答、エラー、頼まれた成果物の添付、Slack の作業中、フォーラムの状態タグ、チャンネル名の状態は残す。

`/control` の既存のプラン表示は残す。管制が OFF でも、質問を出しているセッション画面 (`session-logs`) は `progress_status` イベントを読む。

## JSON

質問の型は `discord_pending_questions.options_json` と、イベント kind `pending_question`。session-logs の `AskUserQuestionModal`（`web/src/pages/session-detail/SessionModals.tsx`）がそのイベントの JSON を読んで出す。質問自体は Discord にも出す。

進捗と状態は同じ読み方にする。作業段階の更新と、変わったプラン更新で、イベント kind `progress_status` を足す。payload がその JSON。session-logs は `progressStatusFromEvents` で、時刻と id が最新の payload を読む。`discord_pending_questions` には入れない。`question.posted` もチャット投稿も作らない。

payload:

- `kind`: `progress_status`
- `plan`: 保存済みプランの phase / status / steps / summary / updated_at。無ければ null
- `work_phase`: phase / label / revision / design_summary / reason / approval_reference / updated_at

`serializeSession` の `progress_status` は同じ投影を返す。画面の読み元はイベント。

プラン更新 (`desktop_plan`) は従来どおり metadata と `session_task_records` に保存する。変わった更新だけ `progress_status` を足し、応答は `posted: false` と `drop_reason: "progress_status"`。変化が無い更新はイベントを足さず `drop_reason: null`。チャンネル名用の `work_phase_changed` は残す。

## 出さない

- セッションのプラン進捗（作者 `Claude プラン` / `agy プラン` / `grok プラン`）。
- 状態カード。新しく作らず、既にあるカードは次の更新のとき取り下げる。
- スレッドの「🔄 作業中…」。新しく出さない。
- concordia-monitor の定期更新。
- 管制チャンネルの 1 時間ごとの進捗まとめ。まとめ文の組み立ては残し、Discord には送らない。

## 出す

- 人への質問、回答、エラーの知らせ、頼まれた成果物の添付。
- スレッドの開始そのもの、フォーラムの状態タグ、チャンネル名の状態。これらは投稿本文ではない。
- サービスの生死、費用、審査キュー、人間依頼、管制が指示を届けた件数。
- Slack の作業中表示。

## 残る記録

プラン、進捗ボード、作業段階は Concordia の中に残す。Discord に出ていないことを、記録が無いことや作業が止まったことと扱わない。

## 復旧

この停止を戻すときは `deliverProgressStatusToDiscord` を配達する側に戻し、状態カード・作業中投稿・モニター更新・毎時まとめの投稿を同じ関数の後ろへ戻す。保存した `desktop_plan` はそのまま読める。
