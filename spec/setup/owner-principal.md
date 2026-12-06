---
type: setup
title: "持ち主の識別と操作の権限 (owner principal)"
description: "Concordia の持ち主 (この Cc を動かしている本人) と、持ち主が許した相手 (許可リスト) を env だけで指定する手順。会話以外の操作 (起動・運用操作・終了・マージ・キルスイッチ・PowerShell・リアクションワークフロー・ナレッジ取り込み) とツールの許可・AI の質問への回答は持ち主だけが行える。未設定なら誰も持ち主にならない (fail-closed) ので、配備の前に env を入れる。"
service: concordia
domain: governance
tags:
  - authorization
  - discord
  - slack
  - env
  - setup
status: implemented
related:
  - ../architecture/owner-authority-principles.md
  - ../feature/staff-roster.md
  - config-reference.md
  - discord.md
  - slack.md
updated: 2026-12-06
---

# 持ち主の識別と操作の権限 (owner principal)

> 所属ドメイン: [`governance`](../domains/governance.domain.json)

Concordia (Cc) は、その Cc を動かしている本人 (持ち主) の判断で動く
(原則: `spec/architecture/owner-authority-principles.md` 原則 1・6)。 他の人の依頼は入力であって命令ではない。

## 1. 指定する env

持ち主と、持ち主が許した相手は **env だけ** で指定する。 設定画面・HTTP API・AI セッション
(settings MCP を含む) からは変えられない。 反映は再起動。 値は platform のユーザー ID を
カンマ・空白・セミコロンで区切って並べる。

| env | 意味 |
|-----|------|
| `CONCORDIA_OWNER_DISCORD_IDS` | 持ち主の Discord ユーザー ID (数字 5〜32 桁) |
| `CONCORDIA_OWNER_SLACK_IDS` | 持ち主の Slack ユーザー ID (`U` / `W` で始まる英大文字と数字) |
| `CONCORDIA_TRUSTED_INPUT_DISCORD_IDS` | 持ち主が許した相手 (許可リスト) の Discord ユーザー ID |
| `CONCORDIA_TRUSTED_INPUT_SLACK_IDS` | 同じく Slack ユーザー ID |

- 形式の違う値は持ち主にも許した相手にもならず、起動時に env 名だけをログに出す (値はログに出さない)。
- Discord と Slack は別々に判定する。 Discord の持ち主の ID を Slack で名乗っても持ち主にはならない。
- 両方に載った ID は持ち主として扱う。

## 2. 何が持ち主だけになるか

判定は `src/staff/owner-principal.ts` (純関数) と、env を読む `src/staff/owner-principal-env.ts` に分かれる。
操作の可否は `src/staff/capability-authorization.ts` の `authorizeStaffCapability` 1 か所で決まる。

| 操作 | 持ち主 | 許した相手 (trusted) | その他 |
|------|--------|----------------------|--------|
| 会話 (converse) | 可 | 可 | 可 (入力の扱いは入口が決める) |
| 起動 (Session フォーラム・`/spawn`・`/spawn-plain`・コントロールパネル・Slack `/co-spawn`・`/concordia spawn`) | 可 | 不可 (持ち主へ依頼として通知) | 不可 (持ち主へ依頼として通知) |
| 運用操作 (`session_control`)・終了・移行・キルスイッチ・PowerShell・ナレッジ取り込み | 可 | 不可 | 不可 |
| リアクションワークフローの発火・マージ (🔀・API・操作パネル)・PR のクローズ | 可 | 不可 | 不可 |
| ツールの許可カード (Discord) | 可 | 不可 | 不可 |
| AI の質問への回答 (Discord のボタン・選択・自由入力、Slack のボタン・自由入力) | 可 | 不可 | 不可 |

- 持ち主は社員名簿の役職によらずすべての操作ができる。 持ち主でない人は役職が何であっても断る。
  名簿の役職はマージの監査記録に残るだけになる。
- 許した相手 (trusted) は、起動・承認・回答・操作の権限を一切持たない。 入力の保留を飛ばせるのは、
  別アカウント (組織の API キー) で動くセッションへの入力だけ。 持ち主の個人契約のセッションへの入力は、
  許した相手のものでも保留を通し、持ち主が採る (neco 決定 2026-12-06。 保留そのものは別タスク)。
- 持ち主でない人の起動は実行せず、「持ち主に依頼として伝えました」と返して、持ち主へ DM
  (Discord はその Bot から、Slack はアプリから) で依頼を知らせる。 依頼の本文は依頼者の文章として引用する。
  持ち主が未設定・DM が届かないときは「伝えられなかった」と返し、伝えたとは言わない。

## 3. 配備の手順

**env を入れずに配備すると、持ち主自身も起動・承認・回答・マージができなくなる。** 次の順で進める。

1. 持ち主の Discord ユーザー ID と Slack ユーザー ID を確かめる
   (Discord は開発者モードでユーザーを右クリック →「ユーザー ID をコピー」、Slack はプロフィールの「メンバー ID をコピー」)。
2. Cc 本体と chat worker の両方の env に `CONCORDIA_OWNER_DISCORD_IDS` (Slack を使うなら `CONCORDIA_OWNER_SLACK_IDS` も) を入れる。
   Excubitor 管理なら Excubitor のサービス設定の env に入れる。 `.env` を使う構成なら `.env` に書く。
3. 許可リストに入れる相手がいれば `CONCORDIA_TRUSTED_INPUT_*` を入れる (任意。 操作の権限は付かない)。
4. 新しい版を配備して再起動する。
5. 起動ログに `owner principal: ... are unset` が出ていないことを確かめる。 出ていれば env が届いていない。
6. 持ち主のアカウントで `/spawn` などを試し、通ることを確かめる。 持ち主でないアカウントで試すと、
   断られて持ち主に DM が届く。
7. Discord のサーバーのルールと Slack のチャンネルの説明に、「このサーバー (チャンネル) の発言は、持ち主が採用すると
   持ち主が使う AI 事業者へ送られます。AI の返信には [AI] と表示されます」という旨を掲示する
   (設計 第 4.4 章。 [会話の保留と採用](../feature/conversation-hold.md) §6)。 これは人間の作業。

止めたいとき (誰にも操作させない): `CONCORDIA_OWNER_*` を空にして再起動する。

連合の拠点では、上の env に加えて `CONCORDIA_FEDERATION_ALLOWED_WORKSPACES` (本社から開いてよい作業場所のキー) を入れる。
拠点の持ち主の Discord ID は hello で本社へ名乗られ、本社から拠点を使えるのはその人の操作だけになる
([federation-link.md](../feature/federation-link.md) SPEC-FED-OWNER-CHECK / SPEC-FED-SITE-WORKSPACES)。

## 4. 範囲外 (別タスク)

- 会話スレッドへの他者の発言の保留と採用は [conversation-hold](../feature/conversation-hold.md) (T6) で実装済み。
- 連合 (`src/federation/`) の取り次ぎでの持ち主の照合 → 2026-12-06 (T7) で実装 (SPEC-FED-OWNER-CHECK)。
- 権限を外して動く実行・settings MCP・管理 API の行為者確認。
- 相談の承認者・個人予算の調整・バグバウンティの権限者など、組織としての役職判定 (名簿の役職のまま)。
