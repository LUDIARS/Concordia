---
type: feature
title: "起動時の依頼文の確実な配送"
service: concordia
domain: session-lifecycle
status: implemented
updated: 2026-12-01
---

# 起動時の依頼文の確実な配送 {#SPEC-LAUNCH-BRIEF-DELIVERY}

> 所属ドメイン: [`session-lifecycle`](../domains/session-lifecycle.domain.json)

## 目的

Cc が起動したセッションへ最初の依頼文を届ける。届かなければ黙って active 扱いにせず、
親セッションと Discord スレッドへ知らせて一度だけ送り直す。

## 背景 (2026-12-01、actio:91cd06f8-8293-48af-b074-dc860afe45e7)

repo-brief で立てたリポ担当 3 件で、起動直後の案内と依頼文が届かず、担当は transcript 0 件のまま待機した。
Cc は登録応答の 1.5 秒後に inject を一度だけ流していた。当時の Lictor は登録直後に受信処理の無い
WebSocket を開き、準備後 (今回は 8〜9 秒後) に張り替えていたため、その間の inject は記録も残らず消えた。

## Lictor との I/F

| 向き | 内容 |
|---|---|
| Cc → Lictor | spawn の env `LICTOR_INITIAL_PROMPT_FILE` (依頼文ファイルの絶対 path。UTF-8、64 KiB 以下) |
| Cc → Lictor | 引数渡しの有無に関わらず、後継の依頼文は従来どおり inject する。引数で渡せた起動では Lictor が同じ本文の最初の 1 件を捨てる |
| Lictor → Cc | session event `lictor.initial_prompt.fallback` (`reason`, `provider`) |
| Lictor → Cc | session event `lictor.inject.unsubmitted` / `lictor.inject.dropped` / `lictor.inject.held_startup` |
| Lictor → Cc | 自セッション宛ての WebSocket (`/ws?session=<id>`)。接続後の配送は Lictor が reactor の準備まで保持する |

## 1. 依頼文を起動引数で渡す

- 対象は provider `claude` の起動だけ (Lictor が引数で渡せるのは claude だけ)。
- 後継セッション (relictor / handover / リポ担当): `src/control/launch-brief/successor-spawn.ts` が
  inject するのと同じ文 (`src/control/succession/successor-brief.ts` が組む見出し + 引き継ぎ資料) を
  `src/control/launch-brief/prompt-file.ts` で一時ファイルへ書き、env を付けて起動する。
  書き込みに失敗したら env を付けずに起動する (inject の経路が残る)。
- 初回指示のファイルを持つ起動 (委託、雑用窓口、プロジェクト管制、CDGD、Conflux、テンプレ / 直接 spawn):
  `src/control/launch-brief/launch-argument.ts` が `CONCORDIA_DELEGATION_PROMPT_FILE` と同じファイルを
  env に足す。Lictor は引数で渡せた本文を打鍵しない。Cc はこの経路では inject を追加しない。
- プロジェクトを持たない相談の閉じ込め起動には付けない (閉じ込めたツール設定で複製ファイルを読める保証が無い)。
- Cc のプロセス環境に残った `LICTOR_INITIAL_PROMPT_FILE` は子へ引き継がない (`src/control/spawner.ts`)。

### 一時ファイルの後始末

Lictor は登録応答の後にファイルを読むため、子の登録の時点では消さない。登録後、次のいずれかで消す:
依頼文の到達確認、`lictor.initial_prompt.fallback` の受信、監視の終了 (最終通知・セッション終了)。
spawn が失敗したら直ちに消す。子が登録しないまま残ったファイルは、次の書き込み時に 1 時間を超えたものを消す。
委託の初回指示ファイルは記録の一部なので消さない。

## 2. 配送の確認

子の登録時に、依頼文を持つ Lictor セッション (provider `claude-code` / `codex-cli`) の監視を始める
(`src/control/launch-brief/delivery-watch.ts`、判定は `src/control/launch-brief/delivery-policy.ts`、
実 I/O の結線は `src/api/sessions/launch-brief-runtime.ts`)。

| 観測 | 扱い |
|---|---|
| transcript の user 発言に依頼文の先頭か `initial-prompt.md` がある | 到達。監視を終える |
| 期限 (180 秒) を過ぎて user 発言が 1 件も無い | 未着 |
| 依頼文に関する `lictor.inject.unsubmitted` / `lictor.inject.dropped` | 10 秒後も到達していなければ未着 |
| 期限を過ぎ、user 発言はあるが依頼文が見当たらない | 確認できない。知らせるだけで送り直さない (二重実行を避ける) |
| `lictor.inject.held_startup` | 期限を延ばす (3 回まで) |
| `lictor.initial_prompt.fallback` | 親とスレッドへ知らせ、打鍵経路の到達を同じ期限で待つ (直ちには送り直さない)。`provider-unsupported` と `file-too-large` は想定内として知らせない |
| `lictor.inject.dropped` の reason が `session_ending` | 知らせて監視を終える |
| セッションが終了した | 監視を終える |

未着は親セッション (分かる場合) へ inject し、子のスレッドへ投稿してから、依頼文を一度だけ inject で送り直す。
送り直す文には再送の前置きを付ける (前置きが付くので Lictor の重複除去に捨てられない)。委託はファイルの全文を送る。
送り直した後も期限内に届かなければ、その旨を知らせて監視を終える。

## 3. 登録直後の配送は受信相手を待つ

`src/api/sessions/startup-delivery.ts` が、起動時の案内と後継の依頼文を扱う。

- 登録から 1.5 秒以上待つ。
- Lictor が包むセッションは、そのセッションの WebSocket が接続されるまで待ってから送る。
- 60 秒待っても接続されなければ送る (それでも届かない分は §2 の監視が拾う)。
- 送る順序は案内、依頼文の順。セッションが active でなくなったら送らない。

`lictor.inject.dropped` は [`lictor-inject-notice.md`](lictor-inject-notice.md) の通知の対象にする。

## 不変条件

- INV-1: 通知に依頼文の本文を載せない。
- INV-2: 自動の再送は 1 依頼につき 1 回まで。
- INV-3: 到達を確認できないまま監視を黙って捨てない (セッション終了を除く)。
- INV-4: env に載るファイルの内容は、inject する文と同じにする。

## 境界

- 監視はプロセス内メモリで持つ。Cc の再起動をまたぐ監視は引き継がない。
- 受信相手の有無は WebSocket の接続だけで判断する。受信処理を持たない旧 Lictor の接続は区別できないので、
  その場合の喪失は §2 の監視と再送で拾う。
- 作業中の子で打鍵が順番待ちになると、transcript の user 発言に出ない場合がある。その場合は「確認できない」の
  通知に留まる。

## 復旧

- 担当が依頼文なしで待っている: 子のスレッドと親の通知を見て、`POST /v1/sessions/<id>/inject` で依頼文を送る。
- 引数渡しを止めて従来経路に戻す: この変更を revert して再起動する。永続データの移行は無い。
- 一時ファイル: `<os.tmpdir()>/concordia-launch-briefs/`。消しても以後の起動に影響しない。

## 受入条件

- [x] 後継と初回指示ファイルを持つ claude の起動に env が付き、内容が inject と一致し、後始末される。
- [x] 子の user 発言が来ないとき、親とスレッドへ知らせて 1 回だけ再送し、再送後も無ければ知らせて終わる。
- [x] 受信相手の接続が遅れても、起動時の案内と依頼文は接続後に順に送られる。

テスト: `src/control/launch-brief/launch-argument.test.ts`、`src/control/launch-brief/delivery-watch.test.ts`、
`src/api/sessions/startup-delivery.test.ts`、`src/api/sessions/launch-brief-lifecycle.test.ts`。
