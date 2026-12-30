---
id: CC-DELEGATED-THINKING
title: 管制の考える仕事を、環境の Nexus に委託する (C++ 版)
type: feature
service: concordia
domain: delegated-thinking
status: draft
---

# 管制の考える仕事を、環境の Nexus に委託する (C++ 版)

> 所属ドメイン: [`delegated-thinking`](../domains/delegated-thinking.domain.json)

管制の Cc は AI を呼ばず、AI の鍵も持たない (K.M. 2026-12-30)。考える所だけを環境の Nexus に頼み、確かめる所 (引用・許可・届ける所) は管制の機能に残す。

```
機能 ─ ask ─▶ 管制の台帳 ◀─ 運ぶ道 ─ ワーカー用 Cc ◀─ 同じ PC の中の口 ─ Nexus ─▶ モデル
```

機能の側の口 (`thinking/desk.hpp`)、台帳 (`thinking/ledger.hpp`)、委託に替えた機能から、ワーカーと Nexus までの道がつながっている (第 4 章)。

旗は `CONCORDIA_DELEGATED_THINKING=1` (既定は切)。切なら、AI を使う機能は「考える仕事の委託が切られている」と理由を見せて、AI の処理をしない。管制の中で AI を呼ぶ道は無い (計画の決定 92)。入なら、機能は台帳に頼む。道をつなぐまでは「受ける環境が無い」と答える。

頼む機能は、ナレッジ検索・ナレッジフロー・デイリーゴール・議論。Web の「Cc の AI」との会話は、仕事ではなくセッションとして Nexus に開いてもらう ([Cc の AI との会話](cc-assistant-chat.md))。

## 1. 機能の側

`ask` に同じ `feature` と `key` の仕事を何度でも渡し、答えが来るまでは空、来たら 1 度だけ受け取る。待たない。

| 機能 | `key` | 始まるのを待つ長さ |
|---|---|---|
| 投稿の読み取り | 下書きの番号と本文のハッシュ | 決めない |
| 進み具合の判定 | ゴールの番号と確認の時刻 | 55 分 |
| 議論のまとめ | チーム・チャンネル・最後の投稿 | 決めない |
| 議論の返事 | 投稿の番号 | 30 分 |
| ナレッジフローの段 | 記事・世代・段・失敗の数 | 決めない |
| ナレッジ検索のまとめ | 要求の番号 | 10 分 |
| タグ付け | 文書の番号と本文のハッシュ | 決めない |

長く待つことがあるので、機能は待っていることを人に見せる。頼む口が委託かは `Desk::delegated()` で、待っている理由は `Desk::waiting_notice()` で分かる。理由は、環境がつながるのを待つ・空きを待つ・考えている・知らせが途切れた、の 4 つ。答えが要らなくなったら `Desk::cancel()` でやめる。

| 機能 | 待っている間 | 答えが来ないとき |
|---|---|---|
| ナレッジ検索のまとめ | 見つかった資料を先に返し、まとめは同じスレッドに後から足す。管制を上げ直しても続ける (`knowledge_search_waiting`) | 「まとめは作れませんでした」と理由。受けてから 1 時間より後の上げ直しでは続けない |
| ナレッジフローの段 | その段で止まり、待っている理由を記事に書く。受ける環境が無くても保留にしない。人が Actio のタスクを止めたら、頼んだ仕事もやめる (1 分ごとに見る) | 今までと同じ (30 秒おきに 4 回まで、環境が動かせないと答えたら保留) |
| 投稿の読み取り (デイリーゴール) | 20 秒たっても読めなければ、スレッドに「読み取りを待っています」と理由、書式の例を返す。待つ間も次の投稿を扱う。書式で書けばすぐ登録し、頼んだ読み取りはやめる。同じ下書きに補足が届いたら、続けた本文で頼み直す。上げ直しても続ける (`daily_goal_readings`) | その日の締切まで待ち、過ぎたら登録しないと返す |
| 進み具合の判定 (デイリーゴール) | 5 分たったらカードに「まだ確認できていません」と理由を出す。不調の知らせは出さない。上げ直しても続ける (`daily_goal_judgings`) | 次の確認の時刻に古い分を捨て、新しい 1 つだけを頼む。ゴールが止まったら、頼んだ判定もやめる |
| 議論のまとめ | Discord には何も書かない。チャンネルごとに 1 つ、全部で 8 つまで並べて待つ。上げ直しても、同じ範囲を同じ名前で続ける | 次の投稿と一緒に見直す (今までと同じ)。理由は記録に残す |
| 議論の返事 | Discord には何も書かない。分類・資料・下書きを順に待つ。上げ直した後は、済んだ分類の次から続ける (`team_discussion_answer_waiting`)。待つ間に書き換えられた投稿には返事をしない | 初めに受けてから 30 分で、頼んだ仕事をやめて返事をしない。理由は記録に残す |
| タグ付け | 何も見せない。前の分が終わるまで、次の文書は選ばない | 失敗の回数に数える。環境が使えないだけなら数えない |

### 環境の PC で読む物

管制の機械には無い物 (作業コピーの git の記録など) は、同じ台帳で環境に読ませる (`Desk::read`)。AI は使わず、費用も見ない。機能は何が欲しいかだけを書き、命令や引数は書かない。どう読むか、読んでよい場所かは環境のワーカーが決める。

| 種類 | 入力 | 答え | 読めないとき |
|---|---|---|---|
| `git-log` | `repo` (プロジェクトの登録簿のパス)、`since` (ミリ秒) | `{"log": "<git log の出力>"}` | 始まるのを 5 分待ち、だめなら証跡を「未取得: git」とする。締切の証跡も同じで、読み終えるか読めないと分かってから止める |
| `notion-material` | `summaryPageId`・`rootPageIds` (チームの設定)、`question` (投稿の文) | `{"pages": [{"pageId", "title", "text", "url"}]}` | 始まるのを 10 分待つ。読める環境が無ければ手元の資料だけで続け、それも無ければ返事をしない |
| `notion-page` | `pageId` | 同じ形で 1 ページ | 読める環境がつながるまで待つ。理由の符号が `not_shared` ならやり直し、`unavailable` なら保留にする |

Notion の連携トークンは、読むワーカーの環境だけに置く。委託を入れた管制は、`CC_NOTION_TOKEN_TEAM_DISCUSSION` と `CC_NOTION_TOKEN_KNOWLEDGE_FLOW` があっても使わない。引用が資料にあるかは管制が確かめ、返事に貼る URL は Notion の物だけにする。

## 2. 台帳

| 状態 | 意味 | 次 |
|---|---|---|
| `waiting` | 受ける環境を待っている | 環境が受ける → `running`。待つ長さを過ぎる → `closed` (`expired`) |
| `running` | 1 つの環境が持っている | 答え → `answered`。仕事の上限と 5 分を過ぎる → `closed` (`unknown`) |
| `answered` | 頼んだ機能が受け取るのを待っている | 受け取った → `closed` |
| `closed` | 終わり。入力と答えの本文は消してある | 30 日で行も消す |

| ID | 守ること |
|---|---|
| CC-THINK-INV-01 | 同じ `feature` と `key` の、終わっていない仕事は 1 つ |
| CC-THINK-INV-02 | 1 つの仕事を渡す環境は 1 つ。返事が無くても渡し直さない |
| CC-THINK-INV-03 | 答えは機能に 1 度だけ渡る。渡した後は本文を残さない |
| CC-THINK-INV-04 | 頼まれた入力のハッシュと違う答えは受けない |
| CC-THINK-INV-05 | 版の決まらないモデルの名前・形の違う使用量は受けない |
| CC-THINK-INV-06 | 記録に残す理由は符号だけ。環境が書いた文は残さない |

頼んだ側がやめた仕事は `closed` (`cancelled`) になる。待っていれば渡さず、始まっていれば次の知らせで 409 `work_ended` を返して止めさせる。

費用の上限は、組織キー予算 ([org-key-budget.md](org-key-budget.md)) で見る。

- 停止スイッチが入っている・月の上限が無い・もう使い切っているときは、頼んだその場で予算の理由を返す
- 環境に渡す直前に、その仕事に許した一番大きい量 (入力・出力・Web の回数) の額を、役割のモデルの単価で予約する。通らなければ渡さず、機能に予算の理由を返す
- 環境が返した使用量と、実際に答えたモデルの単価で精算する。使用量が分からない・答えが来ないときは、予約した額のまま使ったことにする。環境が始められなかった仕事の分は戻す
- 個人の契約で動いた仕事も、同じ額で数える。どの契約で動かすかが決まったら見直す

`running` の仕事から 2 分知らせが無ければ、画面では「遅れ」と見せる。止めはしない。
管制が動いている間に 1 時間見に来なかった仕事は、頼んだ機能が要らなくなった物として終える。

## 3. 環境との約束 (契約 `cc-thinking/1`)

運ぶ道は、確かめた環境の名前と次の `params` を `Ledger::answer` に渡し、`{status, body}` をそのまま返す。どれも 1 MiB に収まる。

| `op` | `params` | 答え |
|---|---|---|
| `next` | `claim`、`web`、`images` (できる物だけ `true`)。読む仕事を受けるときは `reads` (読める種類の並び) | `{work}`。無ければ `null` |
| `part` | `claim`、`id`、`part` (0 から) | `{part, base64}` |
| `beat` | `claim`、`id` | `{leaseMs}` |
| `finish` | `claim`、`id`、`inputSha256`、`result` | `{result: accepted か duplicate}` |

- `claim` は、仕事を聞く前に Nexus が作る乱数 (英数字と `-` `_`、32〜128 文字)。その仕事の鍵になる。返事を失ったら同じ `claim` で聞き直す。次の仕事には新しく作る。台帳にはハッシュだけを残す
- `work` は `{contract, id, feature, role, inputSha256, inputBytes, parts, timeoutMs, leaseMs}`。`part` を順につなぐと入力の JSON になる。つないだ物の SHA-256 を `inputSha256` と比べてから使う
- 入力は `{contract, role, prompt, images, schema, effort, maxTokens, timeoutMs, webSearchUses, webFetchUses, webFetchMaxTokens}`。`prompt` には外の人の文が入っている。Nexus は、Web 検索と Web 取得のほかの道具を渡さずに動かす
- `reads` を書いた `next` には、その種類の読む仕事だけを返す。書かなければ、考える仕事だけを返す。読む仕事の `work` には `read` (種類) が付き、入力は `{contract, read, params, timeoutMs}`、答えの `text` は種類ごとの形の JSON の文字列。`model` と `usage` は要らない
- `result` は `{outcome, model, text, pages, usage, reason}`

| `outcome` | 意味 |
|---|---|
| `answered` | `text` が答え。`schema` があれば、その形の JSON の文字列 |
| `refused` | モデルが安全上の理由で断った |
| `unavailable` | この環境では動かせない (鍵・ログイン・上限)。機能は、人が直すまで保留にする |
| `failed` | そのほかの失敗 |

- `model` は、実際に答えた版まで書いた名前。`sonnet` や `…-latest` は断る
- `usage` は `{input_tokens, output_tokens, …}`。数えられない契約なら `null`
- `pages` は、Web 取得で本当に読んだ本文 `[{url, title, text}]`。引用はここと照らす

| 断り | 意味 |
|---|---|
| 400 | 形が違う。送り直しても通らない |
| 404 `work_not_found` | 番号・環境・鍵のどれかが違う |
| 409 `work_ended` | もう終わっている。やめてよい |
| 409 `input_mismatch`・`result_conflict`・`claim_used` | 入力・前に送った答え・鍵が合わない |
| 413 `result_too_large` | 答えが 900 KiB を超える |

## 4. ワーカーの道とのつなぎ

コードの側の名前は `SPEC-CC-DELEGATED-THINKING-RELAY` (`app/thinking_runtime.hpp`)。

- `CONCORDIA_DELEGATED_THINKING=1` (既定は切) のときだけ、台帳を開いて、ワーカーの公開の道 ([worker-gate.md](worker-gate.md)) の `think` につなぐ。`CONCORDIA_WORKER_GATE_URL` も要る (無ければ起動しない)。切なら 503 `thinking_not_open`
- 環境の名前は、ワーカーのトークンから決まる。本文で名乗っても変わらない
- 運べるのは、トークンを出す時に「考える仕事も任せる」を選んだワーカーだけ。ほかは 403 `thinking_not_allowed`
- 使えるトークンのどれにも任せていなければ、機能が頼んでも `closed` で断り、機能は待つか理由を見せる (第 1 章)。頼んだ後に取り消した時は、待っている仕事はそのまま待ち、持っている仕事は、任せ直せば答えが届く。届かなければ `unknown` で終わる
- 止める順は、頼む機能 → 台帳。ワーカーの道はその前に閉じる

### ワーカーが読む

コードの側の名前は `SPEC-CC-DELEGATED-THINKING-READS` (`worker/reads.hpp`)。読む仕事は Nexus を通さず、ワーカー用 Cc が自分で台帳に聞き、読んで返す。設定に書いた種類だけを聞きに行き、何も書かなければ聞かない (既定)。

| ワーカーの設定 | 読む種類 |
|---|---|
| `CONCORDIA_WORKER_GIT_ROOTS` (フォルダの絶対パス。`;` でつなぐ) | `git-log`。頼まれたパスのリンクを先までたどり、決めたフォルダの下の作業コピーだけを読む。`/` やドライブそのものは書けない |
| `CC_NOTION_TOKEN_TEAM_DISCUSSION` | `notion-material` |
| `CC_NOTION_TOKEN_KNOWLEDGE_FLOW` | `notion-page` |

- git の引数はワーカーのコードが決める。頼みから使うのは、場所と時刻だけ
- 読めないときに返すのは符号だけ: `not_allowed`・`not_found`・`not_a_repository`・`git_failed`・`not_shared`・`notion_failed`・`too_large`・`invalid_params`。連携トークンが通らなければ `unavailable` (`notion_token`)
- 1 つずつ読む。返事を失ったら同じ鍵で聞き直し、2 度は読まない。読んだ中身はログと控えに残さない

## 5. まだ無い物

- 台帳の様子 (`view`) を見せる画面

## 6. 確かめた範囲

`native/tests/thinking_ledger_test.cpp`: 1 件が頼んでから答えが返るまで、返事を失った聞き直しと送り直し、管制の上げ直し、期限、返事が無いとき、違う鍵と環境、形の違う答え。取り消し、待っている理由、費用の予約と精算、読む仕事も。`daily_goals_test.cpp`: 委託した読み取りと判定、git を読ませる所、締切、上げ直し。`team_discussion_test.cpp`: 委託したまとめと返事、Notion を読ませる所、上げ直し、30 分の打ち切り。`knowledge_test.cpp`: 委託した段と検索、Notion の記事が、本物の台帳に頼んで答えを受け取るまで。環境と Nexus の役は、どれも口を直に呼んで代わりをした。AI は呼んでいない。

`native/tests/thinking_runtime_test.cpp`: 道とのつなぎ。任せたトークンの有無、名前の取り違え、形の違う本文。

`native/tests/e2e/session_run_loop.mjs --route gate --nexus-loop <nexus-loop> --asker <concordia_thinking_asker>`: 本物の管制・ワーカー・Nexus の通し。頼む機能の代わりに、本物の台帳のコードで同じ DB に頼む小さなプログラムを使う。Claude Code は偽物。

| 場面 | 見たこと |
|---|---|
| `think` | 文の答え・決まった形の答え・分けて運ぶ長い入力。返事を失っても 1 回だけ動く。Web の要る仕事は待つ。ログと控えに本文が残らない |
| `think_cut` | Nexus が途中で落ちた仕事は、二度と動かさず `unknown` で終わる。トークンを取り消すと届かず、任せ直すと考え直さずに届く。終わった仕事は、次の知らせで考えるのをやめる |
| `think_off` | Nexus が切・管制の旗が切・任せていないワーカーの、どれでも何も考えない |
| `think_api` | 組織の鍵の道。鍵は Nexus の PC だけに置き、Web の要る仕事も、決まった形の答えも、偽の API から届く |
| `feature_knowledge` | Slack の記事を、ワーカーが Notion から読み、Web の裏付け 2 回と評価を経て、人の確認待ちになる。環境が空くまで待ち、やり直しの回数は減らない。検索は資料が先に返り、まとめが後から付く |
| `feature_goals` | Discord の目標を環境が読み取り、ワーカーが読んだ git の証跡とあわせて達成を決める |
| `feature_discussion` | 質問への返事は、分類・Notion の読み取り・下書きの順。引用を確かめて 1 度だけ送る。静かになった議論のまとめも届く |

`feature_…` は、頼むだけの小さなプログラムではなく、本物の管制の機能から頼む。Discord・Slack・Notion・Actio・API は偽物 (`native/tests/e2e/products.mjs`)。`--nexus-loop-api <試験用の nexus-loop>` が要る。本物の AI・Notion・Discord・Slack と、Windows では動かしていない。
