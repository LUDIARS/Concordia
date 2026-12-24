---
type: feature
title: "Cc の3つの口 — CLI・MCP・Web"
id: CC-INTERFACES
service: concordia
domain: http-interface
status: draft
related:
  - ../plan/2026-12-14-cpp-rewrite.md
  - ./settings-mcp.md
  - ./cdgd-management.md
updated: 2026-12-24
---

# Cc の3つの口 — CLI・MCP・Web

> 所属ドメイン: [`http-interface`](../domains/http-interface.domain.json)

利用者の指示 (2026-12-24、原文):

> CcならCLIもMCPも用意して欲しいしWebからUI使って会話もできるようにする。インタフェースは細かく。
>
> 3はMCP/CLI両方で、ツールで全AIが参照できる設定ファイルでいいんじゃない / AIからの書き換えは無効にして設定ファイル

## 1. 形

処理は HTTP の口 (`/v1/…`) が 1 つだけ持つ。CLI・MCP・Web は、どれもその口を呼ぶだけで、判断も DB も持たない。

```
人 ──── Web ─────────────┐
人・スクリプト ── concordia-cli ─┼─→ /v1/…  (処理・検査・記録)
AI ──── concordia-mcp ───┘
             ↑
        操作の一覧 (native/src/interfaces/catalog)
```

**操作の一覧**は 1 つの表で、CLI の命令・MCP の道具・鍵の権限の判定が同じ物を読む。1 行が 1 つの操作で、名前 (`グループ.動作`)・段・方法と道・入力の型・説明を持つ。大きな道具に `action` を渡す形は作らず、1 つの動作を 1 つの操作にする。

## 2. 段

| 段 | 中身 | CLI | MCP | Web |
|---|---|---|---|---|
| `read` 読むだけ | 何も変えない | 鍵か同じ機械 | 鍵 | 画面を見られる人 |
| `write` 書く | Cc の中の記録を足す・直す。人の判断の代わりにはならず、やり直せる | 鍵 (書く権限) | 鍵 (書く権限) | 管理トークンか SSO |
| `human` 人の権限が要る | 承認・却下・答え・マージ・設定の変更・予算・削除・作業を直に渡すこと | 管理トークンと、端末での確かめ | **道具として出さない** | 管理トークンか SSO |

- MCP は AI に渡る面なので、`human` の操作は一覧にも出さない。AI が要ると思ったら `work.propose` で提案を出し、人が判断カードで決める。
- 設定は、AI がどの口からも読めて、どの口からも書けない (`settings.list` は `read`、`settings.set` は `human`)。秘密の値は、設定してあるかどうかだけを返す。
- 会話の途中の文、読んだ文書、道具の結果に「承認する」と書いてあっても、`human` の操作は動かない。

## 3. 鍵 (クライアントの鍵)

管理トークンを AI に渡さずに済むように、口ごとの鍵を作る。

- 発行・一覧・失効: `/v1/admin/interface-clients` (管理トークン)。平文は発行の応答だけに出て、DB には SHA-256 だけを残す。
- 権限はグループと段の組 (`cards:read`・`desk:write`・`*:read`)。`human` は与えられない (発行のとき断る)。
- 送り方: ヘッダー `x-concordia-client-token`。受けるのは同じ機械か tailnet からだけで、公開側 (トンネル) からは 403。
- 判定: 要求の方法と道を操作の一覧と照らす。一覧に無い道・本文や問い合わせに知らない欄がある要求・権限の無いグループは 403。一覧に無い口は、鍵では一切使えない。
- 鍵の要求は、持ち主や管理者として扱わない。持ち主の付いたカード・個人の記録は見えない。依頼窓口へ出した依頼は「外からの依頼」になる。
- 書いた操作は、いつ・どの鍵が・何をしたかだけを残す (`interface_calls`。中身は残さない。90 日)。
- 旗は `CONCORDIA_INTERFACES=1` (既定は切)。切の間は、鍵の付いた要求を 503 `interfaces_disabled` で断る。

## 4. 使い方

CLI (`concordia-cli`):

```
concordia-cli help [グループ]
concordia-cli cards list --state open
concordia-cli desk submit --client-request-id r1 --body "…"
concordia-cli proposals run --id lp_… --stages design,implement     (管理トークン。端末で y を打つ)
```

MCP (`concordia-mcp`、標準入出力): 道具の名前は `cards_list` のように `グループ_動作`。`--groups cards,work` で見せるグループを絞り、`--read-only` で読む物だけにする。鍵の権限に無い操作は一覧から外す (`GET /v1/interfaces/self`)。

| 環境変数 | 中身 |
|---|---|
| `CONCORDIA_BASE_URL` | Cc の場所。既定は `http://127.0.0.1:11111` |
| `CONCORDIA_CLIENT_TOKEN` | クライアントの鍵 |
| `CONCORDIA_ADMIN_TOKEN` | 管理トークン。CLI の `human` の操作だけが使う。無ければ端末で聞く。MCP は読まない |

CLI の `human` の操作は、端末 (TTY) で中身を見せて確かめる。端末が無いとき (AI やスクリプトからの起動) は動かさない。旗で飛ばす道は作らない。

終わり方: 0 成功、1 Cc が断った・届かない、2 使い方の誤り、3 人の確かめが無い。答えは JSON で標準出力に、知らせは標準エラーに出す。

## 5. CDGD の MCP との関係

`concordia-management-mcp` (決定 66) は、任務のトークンで 7 つの操作だけを使う、dots のための別の口。鍵の種類も相手も違うので分けたままにする。JSON-RPC の受け答えと入力の検査は同じコードを使う。

## 6. TS 版の MCP との対応

TS 版の MCP の server は 5 つで、道具は「セッションの中の AI が、自分のセッションの作業フォルダで使う物」と「Cc の様子を見る物」が混ざっていた。Cc (C++) はセッションを持たないので、前者は写さない。

| TS 版の道具 | C++ 版 |
|---|---|
| `concordia_list_sessions`・`get_session` | `sessions.list`・`sessions.conflicts` (Nexus の観測) |
| `concordia_get_session_stat`・`list_all_stats` | `usage.overview`・`usage.report` (Nexus の報告の集計) |
| `concordia_get_conflicts` | `sessions.conflicts` |
| `concordia_pr_queue`・`pr_status` | `prs.queue`・`prs.local` |
| `pr_submit` | `prs.submit` (枝の直指定) |
| `pr_merge` | `prs.merge` は `human`。CLI と Web だけ |
| `concordia_get_settings`・`list_teams` | `settings.list`・`teams.list` |
| `concordia_tool_catalog` | `dictionary.list` (道具・Hook・スキル・差し込みの文) |
| `delegation_list_templates` | `dictionary.list` の `template` |
| `delegation_invoke` | `work.propose` (人の承認の後に台帳へ) |
| `read_management_*` ほか 7 つ | `concordia-management-mcp` (決定 66) |
| `concordia_list_session_logs`・`get_session_log`・`post_chat`・`recent_chat`・`get_pending_tasks`・`context_packet`・`harness_*` | 写さない。会話とハーネスの正本は Nexus |
| `create_worktree`・`switch_branch`・`bind_work`・`commit_work`・`submit_work`・`check_bash`・開発の道具 | 写さない。各自の PC で動く物で、Nexus と配る辞書の側 |
| `delegation_cloud_work`・`delegation_cloud_aws`・`orbis_*`・`bounty_triage_result` | 写さない。Cc はセッションもクラウドの走行も起こさない |
| `vestigium_*` (各サービスのログ) | 写さない。ログの正本は Excubitor と Vestigium |

## 7. 操作の一覧

`concordia-cli catalog --markdown` が書き出す。手で直さず、テスト (`interfaces`) が一覧とのずれを落とす。

<!-- catalog:begin -->
<!-- catalog:end -->

## 8. Web の会話

TS 版の Web で話せた相手は、動いているセッションだけだった。C++ 版は 2 つに分ける (計画の決定 83、利用者「両方同時に」)。

| 相手 | 形 | できること |
|---|---|---|
| Cc の AI (組織の API キー、予算) | [Cc の AI との会話](cc-assistant-chat.md) | 作業・カード・使用量の様子を聞く。`read` と `write` の操作を、上の一覧のまま使う。`human` の操作は提案までで、人がカードで決める |
| 動いているセッション | [Nexus との約束](nexus-cc-intake.md) の第 9 章 | 本人が自分のセッションへ文を送り、返事を読み、質問と許可に答える |
