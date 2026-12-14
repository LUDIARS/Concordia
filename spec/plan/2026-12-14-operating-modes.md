---
type: plan
title: "Concordia の役割 (サービスの Hub) と運用モード (ソロ / 組織)、dots の仕事の付け替え、Cernere での認証 — 設計案 v0.4 とレビュー"
service: concordia
domain: governance
status: draft
tags:
  - design
  - review
  - operating-mode
  - cernere
  - personal-contract
related:
  - plan/2026-12-14-nexus-split.md
  - plan/2026-12-05-distributed-execution-design.md
  - plan/2026-10-15-cf-cernere-sso.md
  - feature/gen5-flow-driver.md
  - feature/web-sso.md
  - feature/personal-contract-auto-stop.md
  - feature/separate-account-one-shot.md
  - feature/control-cards.md
  - feature/agent-instructions-bridge.md
  - feature/trust-boundaries.md
  - feature/gen5-flow-status.md
  - design/hub-status.md
  - data/log-retention.md
updated: 2026-12-14
---

# Concordia の役割と運用モード

## この文書について

- 状態: LLM が作成した draft。下の「持ち主の決定」を除き、人間の承認は無い。コードの実装・サービスでの確認はしていない。
- 規約の読みは作成者 (LLM) の解釈で、法的助言でも事業者の許諾でもない。
- 関係: [Nexus の切り出し](./2026-12-14-nexus-split.md) と対になる。Nexus は持ち主個人の AI 実行、この文書は Cc 自身がどの契約で、誰に対して動くかを決める。[分散実行 v0.5](./2026-12-05-distributed-execution-design.md) の「Cc は個人契約で AI を呼ばない」は、この文書で「組織モードの Cc は」に狭める。食い違うときはこの文書を優先する。

### 持ち主の発言 (2026-12-14、原文)

> Concordiaにソロモードと組織モードを新たに用意します。
> dotsの仕事は別のLLM判断に任せて、APIを使用したLLMまたはローカルLLMで運用します。
> ソロモードの場合のみサブスク運用可能ですが、組織の運用を不可能にします。
> CcはCrで認証するようにします

> で、最後重要ですがCcは各サービスと接続を持ち、それぞれのサービスがいまどのようなステータスにあるのかを確認するHub的な役割となります。

### 持ち主の決定

| # | 決定 |
|---|---|
| M0 | Cc は各サービスと接続を持ち、それぞれのサービスが今どの状態にあるかを確かめる Hub になる (第 0 章) |
| M1 | Cc に運用モードを 2 つ用意する: ソロ (`solo`) と組織 (`org`) |
| M2 | サブスク (個人契約) で AI を動かせるのはソロモードだけ。ソロモードでは組織の運用をできなくする |
| M3 | dots が担っていた仕事は Cc 自身の LLM の判断に移し、API の LLM かローカルの LLM で動かす |
| M4 | Cc の利用者の認証は Cernere (Cr) で行う |

### v0.2: 未決への回答 (2026-12-14、原文)

> 1はないです。想定しません。なおソロモードでもCrは使います。
> 2うつします
> 3Ccに管理者かどうかの判断があります。社員ですね。
> 4機能ごとに指定できるようにして判断の蒸留
> 5しません。Nexusは個人運用が可能なソリューションです。
> 6Ccの実装にしますが機能ごとに決めます。相談は切り離したので別で構いません。
> 7LUDIARSでGen5に乗るサービスは全部です。
> 8設計として置いてください。

| # | 決定 | 反映した箇所 |
|---|---|---|
| M5 (Q1) | Cernere が落ちたときの非常口は作らない。ソロモードでも Cernere で認証する | 第 3 章、R4 |
| M6 (Q2) | Muse も Nexus へ移す。Cc の指令ブリッジは撤去する | 第 4 章、R6 |
| M7 (Q3) | 管理者かどうかは Cc の判断 (社員名簿) で決める。Nexus の残量を見られるのは Cc が管理者と判断した社員 | 第 0.3 章、第 3 章、第 5 章、R3 |
| M8 (Q4) | 管制の判断に使う LLM は機能ごとに指定できるようにし、判断を蒸留する (API の LLM の判断をローカルの LLM へ移す) | 第 4.2 章 |
| M9 (Q5) | 組織モードの Cc は、持ち主のセッションを API キーで動かすことはしない。個人の作業は Nexus で行う (Nexus は個人で運用できる) | 第 1.2 章、第 2 章、R2 |
| M10 (Q6) | Hub の役割の外の機能も Cc の実装に残し、残し方は機能ごとに決める。相談は既に切り離したので、この文書の対象外 | R0 |
| M11 (Q7) | Hub がつなぐのは、LUDIARS で Gen5 に乗るサービスすべて | 第 0.1 章 |
| M12 (Q8) | 状態の口の型は、設計の文書として置く | [Hub の状態の口](../design/hub-status.md) |
| M13 | Hub は Cc 独自に作る。Corpus (汎用の hub フレームワーク、`/.well-known/corpus-service.json`) の上には載せない | 第 0.2 章、R10 |
| M14 | 判断の蒸留は Famulus (ローカル LLM のスポナーと切り替え機) に任せる | 第 4.2 章、R11 |

---

## 0. Cc の役割: サービスの Hub

### 0.1 位置づけ

Cc の中心の役割を「各サービスと接続を持ち、それぞれが今どの状態にあるかを確かめる Hub」に置く。管制モニターは、この Hub が集めた状態を人に見せる画面になる。今まで Cc が持っていた「AI のセッションを起動して回す」役割は、個人契約の分を Nexus へ出し (Nexus N2)、組織の分は組織モードの API キーで動かすものに絞る。

| 層 | 受け持つ | 正本 |
|---|---|---|
| 死活 (プロセスが動いているか、ポート・応答) | Excubitor | Excubitor の監視。Cc は読むだけ (CC-SS-01 のまま) |
| **サービスの状態** (そのサービスが今、業務として何をしていて、何が詰まっているか) | **Cc (Hub)** | 各サービス。Cc は接続を通して読み、写しを持つ |
| 人の判断が要るもの | Cc の管制カード | 出所のサービス (control-cards の「出所が正本」のまま) |

**接続するサービス (M11)**: LUDIARS で Gen5 に乗るサービスすべて。一覧の正本は Gen5 のステップの表 (`src/gen5-flow/domain/steps.ts`、[gen5-flow-status](../feature/gen5-flow-status.md) CC-GEN5-STATUS-04) とし、この文書に写しを持たない。表にサービスが加われば、Hub の接続先にも加わる。2026-12-14 時点の表は Ingenium・Concordia・Discutere・Conflux・Actio・Anatomia・Augur・Revisor (Voluptas と Terpsichore は本社 PC の Excubitor の catalog に無く、表に載っていない)。

Gen5 の表に無いが、Hub が別の理由でつなぐもの:

| サービス | 理由 |
|---|---|
| Excubitor | 死活の正本 (上の表の死活の層) |
| Nexus | 持ち主の個人実行の観測とカード ([Nexus](./2026-12-14-nexus-split.md) 第 6 章) |
| Cernere | Cc の利用者の認証 (第 3 章)。Hub は接続の状態だけを見る |

「サービスの状態」の例: Actio なら未着手・進行中のタスク数と最新のタスク、Revisor なら審査中・失敗・マージ待ちの PR、Conflux なら潮流の開閉。中身の型は [Hub の状態の口](../design/hub-status.md)。

### 0.2 接続の形

- **Cc 独自の Hub (M13)。** Corpus の上には載せず、Cc が各サービスの口を直接読む。Corpus のマニフェスト (`/.well-known/corpus-service.json`、今は Actio だけが出す) とは別の口になる (R10)。
- **状態の受け口を揃える。** 各サービスに、Hub 向けの状態の口を 1 つ置いてもらう (`GET /v1/hub/status`)。中身は固定の型で、定義は [Hub の状態の口](../design/hub-status.md) に置く (M12)。サービスごとの細かい状態は、そのサービスの画面へのリンクで見る。
- **読み方**: Hub が定期的に読む (pull)。状態の変化をすぐ知りたいサービス (Nexus のカードなど) は、サービスから Hub へ知らせる口 (push) も使えるが、push は「読み直しの合図」として扱い、正本は pull で読んだ値にする。
- **読めないときは推測しない。** 読めない・古い値は `unknown` と出し、前の値を「今の状態」として出さない (CC-SS-04 と同じ考え)。
- **Hub はサービスの状態を書き換えない。** 人の操作 (カードへの回答など) は、そのサービスの既存の口へ渡すだけにする (CC-HUB-INV-02)。
- **接続の認証**: サービスと Hub の間は、サービスごとの鍵 (今の Nexus 専用の鍵と同じ形) か、Cernere の project の接続で受ける。人のログイン (Cernere の企業セッション) は使わない。

### 0.3 モードとの関係

- 接続するサービスの一覧は、モードで変わらない。ソロでも組織でも、Hub は同じ形でサービスの状態を集める。
- 見せる範囲は Cc の社員名簿の判断 (管理者か) で絞る (M7)。Nexus の走行・残量など個人に紐付く状態は、その持ち主と、Cc が管理者と判断した社員に見せる。

---

## 1. 運用モード

### 1.1 決め方

- env `CONCORDIA_MODE` (`solo` | `org`) で決める。起動時に 1 回読み、動いている間は変えない。値が無い・それ以外なら起動しない (既定値を置かない。どちらで動いているかを取り違えないため)。
- 既存の `CONCORDIA_GEN5_MODE` ([gen5-flow-driver](../feature/gen5-flow-driver.md) CC-GEN5-DRIVE-00) は `CONCORDIA_MODE` に揃える。移行の間は `CONCORDIA_GEN5_MODE` が `CONCORDIA_MODE` と同じ値なら受け、違えば起動しない。揃ったら `CONCORDIA_GEN5_MODE` を消す。
- モードは管制モニターの上部と `/v1/health` に出す。

### 1.2 モードごとの違い

| 項目 | ソロ `solo` | 組織 `org` |
|---|---|---|
| 利用者 | 持ち主 1 人。Cernere の利用者 1 人に固定する (§3) | Cernere で認証した社員。権限は Cc の社員名簿で決める (M7) |
| 個人契約 (Claude Code・Codex CLI のログイン) | 使える: 持ち主のセッション、ソロの個人プロダクト (gen5-calliope など、T9a の `personal`) | 使えない。起動の時点で断る (§2) |
| 持ち主の個人の作業 (セッション) | Cc で扱う (個人契約) | Cc では扱わない。Nexus で行う (M9) |
| API キー (組織名義)・ローカル LLM | 使える | これだけを使う |
| 組織の機能 (§1.3) | 登録しない (経路も画面も無い) | 使える |
| Discord / Slack | 持ち主の発言だけを受ける。持ち主以外の発言は保留せず捨てる | 今のまま (持ち主以外の発言は保留、T6) |
| 管制の判断 (旧 dots の仕事、§4) | API の LLM かローカルの LLM | 同じ |
| Nexus との接続 | 受ける | 受ける (§5) |

### 1.3 「組織の運用」に当たる機能

ソロモードで登録しないもの。各機能の spec の「所属ドメイン」で判定し、ここに無い機能は両方のモードで動く。

| 機能 | spec |
|---|---|
| チーム、社員名簿、参加者 | [teams](../feature/teams.md)、[staff-roster](../feature/staff-roster.md)、[participants](../feature/participants.md) |
| 連合 (拠点・ワーカーの接続) | [federation-link](../feature/federation-link.md)、[federation-gateway-boundary](../feature/federation-gateway-boundary.md)、[federation-role-settings](../feature/federation-role-settings.md) |
| 子会社・組織外の依頼者の受付、Cc 経由の相談 | [subsidiary-delegation](../feature/subsidiary-delegation.md)、[tech-consultation](../feature/tech-consultation.md)、[separate-account-session](../feature/separate-account-session.md) |
| チームの議論・朝会・レビュー | [team-discussion-conversation](../feature/team-discussion-conversation.md)、[team-standup-and-review](../feature/team-standup-and-review.md) |
| バグバウンティ、CDGD マネジメント | [bug-bounty](../feature/bug-bounty.md)、[cdgd-management](../feature/cdgd-management.md) |
| 持ち主以外の発言の保留と採用 | [conversation-hold](../feature/conversation-hold.md) |

「登録しない」は、HTTP の経路・Discord / Slack のコマンド・画面のメニュー・定時ジョブを起動時に組み立てない、という意味にする。設定で OFF にするだけだと、設定の書き換えで組織の運用に戻せてしまう。

### 1.4 「組織の運用を不可能にする」の確かめ方

ソロモードの起動時に次を確かめ、1 つでも当たれば起動しない (CC-MODE-INV-03)。

- 組織の機能の env (`CONCORDIA_FEDERATION_*`、`CONCORDIA_TRUSTED_INPUT_*`、子会社・相談の設定など) が入っている。
- 持ち主の Cernere の利用者が決まっていない (§3)。

DB に組織の機能の行 (チーム、名簿、連合の相手) が残っていても起動は止めない。読み書きする経路が無いので使われない。組織モードへ戻したときにそのまま使える。

## 2. 契約の振り分け

| 起動の経路 | ソロ | 組織 |
|---|---|---|
| 持ち主のセッション (Web・Discord・Slack・CLI から持ち主が起動) | 個人契約 | 扱わない。個人の作業は Nexus (M9) |
| 個人プロダクト (gen5-calliope など、T9a の `personal`) | 個人契約 | 扱わない。組織の処理として要るものは、組織の処理として API キーで登録し直す |
| 組織の作業のセッション (組織のタスク・委託) | 組織の機能が無いので起きない | API キー (Claude Code・Codex CLI の API キー認証) |
| Cc 自身の推論 (ガード・分類・要約、[separate-account-one-shot](../feature/separate-account-one-shot.md)) | API キーかローカル LLM (今のまま) | 同じ |
| 管制の判断 (§4) | API キーかローカル LLM | 同じ |
| 他人起点・無人の処理 | 組織の機能が無いので起きない。残るもの (定時ジョブなど) は API キーかローカル LLM | API キーかローカル LLM |

- 組織モードでは、どの経路でもホストの CLI のログインに落ちないようにする。T3 で入れた「`--bare`、起動ごとの空の設定フォルダ、子の env の許可リスト」を、ワンショットだけでなくセッションの起動 (Lictor 経由を含む) にも広げる (CC-MODE-INV-02)。
- 組織モードで API キーが無い・上限に達したときは止める。ソロへは落とさない。
- T9a の起点の判定 (`self` / `self-automation` / `other`) はソロモードでも残す。ソロでも、無人の処理 (`self-automation`) を個人契約で動かすのは個人プロダクトとして登録したものだけ。

## 3. Cernere での認証

[Cernere SSO の計画](./2026-10-15-cf-cernere-sso.md) と、実装済みのゲート (`src/web-sso/`、公開ホストだけに企業セッションを求める) を広げる。

| 入口 | 今 | これから |
|---|---|---|
| 公開ホスト (Cloudflare Access 経由) | Cernere の企業セッションを求める (owner / admin だけ) | 同じ。ソロは持ち主の Cernere の利用者だけ |
| Tailscale・本社 PC のブラウザ (Host が IP) | 認証なし (通った人は全員管理者) | Cernere の企業セッションを求める |
| loopback の HTTP API (同じ PC のプロセス、Lictor・Excubitor・Nexus など) | 認証なしか、管理トークン・内部トークン | 人のログインには使わない。プロセスごとのトークンで受ける (今のまま) |
| Discord / Slack | Discord / Slack の ID と env の持ち主 (`CONCORDIA_OWNER_*`) で判定 | Discord / Slack の ID を Cernere の利用者に結び付け (Cernere の connection)、Cernere の利用者で判定する |

- 認証は Cernere、権限は Cc。Cernere は「誰か」を確かめ、その人が管理者かどうかは Cc の社員名簿で決める (M7)。
- ソロモードの持ち主: env `CONCORDIA_OWNER_CR_USER_ID` の Cernere の利用者 1 人。Cernere で認証できても、この利用者でなければ 403 (CC-MODE-INV-04)。ソロでも Cernere を使う (M5)。
- 組織モード: Cernere で認証した人を社員名簿と照らし、管理者は管理、それ以外は自分の操作だけ。名簿に無い人は 403。今の「通った人は全員管理者」をやめる。
- Cernere に届かないとき: 人のログインはすべて拒否する (CC-SSO-INV-01 のまま)。非常口は作らない (M5)。今の S-SSO-2 (Cernere が落ちても Tailscale / loopback から入れる) はやめる。

## 4. dots の仕事の付け替え

Cc が dots に渡していた仕事を、Cc 自身の判断に移す。判断は API の LLM かローカルの LLM (今ある Ollama の `gemma4-12` など) で動かす。

| dots の仕事 | 付け替え先 | 今の仕様 |
|---|---|---|
| 管制カードの捌き (優先度・担当・催促の時刻・催促文・まとめ先) | Cc の判断 `card-triage` | [control-cards](../feature/control-cards.md) CC-V5-INV-04・09 |
| 定時ジョブの外部エージェント委託 | Cc の判断、または Cc の委託 (API キー) | [parttimer-agent-dispatch](../feature/parttimer-agent-dispatch.md) |
| 依頼窓口への依頼の投入 | 人 (Web・Discord) と管制だけにする。外部エージェントからの投入口を閉じる | [request-desk](../feature/request-desk.md) |
| 動いているセッションの観測の定期報告 (#9) | やめる。管制モニターで見る | [control-session](../feature/control-session.md) CC-CTL-INV-11 |

- 判断の出力は今の dots の回答と同じ検査を通す: 不明・閉じたカード・範囲外の値は捨てる、明示値は上書きしない (CC-V5-INV-04・09)。判断の担い手が替わっても、検査は Cc の純関数のまま変えない。
- どちらの LLM も使えなければ判断をせず、カードを空欄のまま出す (人が捌く)。個人契約へは落とさない (CC-MODE-INV-05)。
- 指令ブリッジ (宛先 `dots` と `muse`) は撤去する。dots と Muse は持ち主個人のエージェントとして Nexus の受け口だけを使う ([Nexus](./2026-12-14-nexus-split.md) N5、M6)。

### 4.2 機能ごとの指定と判断の蒸留 (M8)

**機能ごとの指定**: 判断の機能 (カードの捌き、定時ジョブの振り分け、Cc 自身の推論のガード・分類・要約など) ごとに、使う LLM を設定で決める。

| 設定 `judge.<機能>.mode` | 動き |
|---|---|
| `api` | API の LLM の判断を使う |
| `local` | ローカルの LLM の判断を使う |
| `distill` | API の LLM の判断を使い、同じ入力でローカルの LLM にも判断させて、両方を記録する (蒸留の期間) |

**受け持ち (M14)**: 蒸留は Famulus に任せる。Cc は判断を Famulus に依頼するだけにし、ローカル LLM の起動 (Famulus のスポナー)・記録・一致率・生徒のモデルの選択 (Famulus の切り替え機と FT レジストリ) は Famulus が持つ。

| 受け持ち | Cc | Famulus |
|---|---|---|
| 機能ごとの `mode` (`api` / `local` / `distill`) | 持つ (設定) | 受け取って従う |
| 判断の入力と、出力の検査 (CC-V5-INV-04・09) | 持つ | — |
| API の LLM の呼び出し (教師) | 持つ (T3 の組織名義のキー) | — |
| ローカル LLM の呼び出し (生徒) | — | 持つ (`oneShot()`) |
| 記録 (入力・教師の判断・生徒の判断・人の訂正) と一致率 | 人の訂正を Famulus へ送る | 持つ |
| few-shot の例の選び方、FT モデルの登録 | — | 持つ (FT レジストリ) |
| `local` への切り替え | 管理者の操作で行う (CC-MODE-INV-06) | 一致率を出すだけで、自分では切り替えない |

Famulus は今、スポナーと切り替え機を持つが、蒸留 (記録と一致率) は持っていない。Famulus の新しい機能として、Famulus のリポジトリで設計・実装する (M-4 の前提)。2026-12-14 の持ち主の決定で、Famulus は C++ で作り直し、単体の性能判断テスト (`famulus eval`) を持つ。設計は Famulus の `spec/plan/2026-12-14-cpp-rewrite-and-eval.md`。蒸留の口は `famulus judge` / `famulus distill` で、教師 (API の LLM) の判断は Cc が渡し、Famulus は API の LLM を呼ばない。下の流れは、その機能に求める動きを Cc の側から書いたもの。

**蒸留の流れ**:

1. 新しい機能は `distill` で始める。API の判断が正 (教師) で、ローカルの判断は記録するだけで使わない。
2. 記録 (`judge_records`: 機能・入力・API の判断・ローカルの判断・検査の結果・人が直したか) から、機能ごとに一致率を出す。人がカードの捌きを直したときは、直した値を正にする。
3. ローカルの LLM には、記録から選んだ例を few-shot としてプロンプトに入れる。モデルの追加学習 (fine-tune) は、few-shot で一致率が足りない機能だけ後で検討する。
4. 一致率が基準 (既定: 直近 200 件で 95%) を超えた機能を管制モニターに出し、管理者が `local` に切り替える。自動では切り替えない。
5. `local` にした後も、一定の割合 (既定 5%) で API にも判断させて一致率を見続ける。基準を下回ったら管理者に知らせる。

**使える既存の部品**: Lapilli の `@ludiars/blackbox` (LLM の判断 → ルールへの昇格 → LLM からの卒業。影評価つき、SQLite 対応) は、Famulus が蒸留の記録と一致率を作るときの部品の候補にする (使うかは Famulus の設計で決める)。

**記録の扱い**: 記録の入力には、カードの本文など人の発言が入る。保存期間は [log-retention](../data/log-retention.md) の本文の期間 (既定 30 日) に従い、人ごとの削除 (`/v1/privacy`) の対象にする。few-shot に使う例は、期間を過ぎる前に、人の名前・ID を伏せた形で別に残す (R8)。

## 5. Nexus との関係

- Nexus は持ち主個人の PC で個人契約を使う。Cc のモードに関係なく、Nexus → Cc は観測とカード、Cc → Nexus はカードへの回答の写しだけ ([Nexus](./2026-12-14-nexus-split.md) 第 6 章)。Cc から Nexus の AI は起動しないので、組織モードの Cc が Nexus と接続しても M2 に反しない。
- Cc の管制モニターでの残量の表示 (Nexus N8「管理者だけで見る」): 管理者かどうかは Cc の社員名簿で決める (M7)。ソロでは管理者 = 持ち主。
- 組織モードの Cc は持ち主の個人の作業を扱わないので (M9)、個人の作業は Nexus で行い、Cc は Hub として Nexus の状態を見るだけになる。

## 6. 不変条件

| ID | 内容 |
|---|---|
| CC-HUB-INV-01 | Hub が出すサービスの状態は、そのサービスから読んだ値だけ。読めない・古い値は `unknown` とし、推測で埋めない |
| CC-HUB-INV-02 | Hub はサービスの状態を自分で書き換えない。人の操作はそのサービスの既存の口へ渡す |
| CC-HUB-INV-03 | 死活の正本は Excubitor、サービスの状態の正本は各サービス。Hub は写しだけを持つ |
| CC-MODE-INV-01 | `CONCORDIA_MODE` が `solo` か `org` でなければ起動しない。動いている間はモードを変えない |
| CC-MODE-INV-02 | 組織モードでは、どの起動経路でも個人契約 (ホストの CLI のログイン) を使わない。API キーが無ければ止める |
| CC-MODE-INV-03 | ソロモードでは組織の機能 (§1.3) を登録しない。組織の機能の env があれば起動しない |
| CC-MODE-INV-04 | 人の操作は Cernere で認証し、権限は Cc の社員名簿で決める。ソロでは持ち主の利用者 1 人だけを通す。Cernere に届かなければ拒否し、非常口を持たない |
| CC-MODE-INV-05 | 管制の判断は API の LLM かローカルの LLM だけで動かす。どちらも使えなければ判断せず、人に渡す |
| CC-MODE-INV-06 | 判断の機能を `local` へ切り替えるのは管理者の操作だけ。一致率が基準を超えても自動では切り替えない |
| CC-MODE-INV-07 | 組織モードの Cc は持ち主の個人の作業 (セッション・個人プロダクト) を扱わない |

## 7. 段階

| 段階 | 中身 |
|---|---|
| H-1 | [Hub の状態の口](../design/hub-status.md) を Cc の受け手として実装し、Excubitor の死活と、今ある接続 (Actio・Revisor) を管制モニターに 1 サービス 1 行で出す |
| H-2 | Gen5 の表のサービスと Nexus に状態の口を足し、Hub に接続する (各リポジトリの作業) |
| M-1 | `CONCORDIA_MODE` の導入と検査 (INV-01)。`CONCORDIA_GEN5_MODE` を揃える。画面と health にモードを出す |
| M-2 | 組織モードの起動経路の固定 (INV-02)。T3 の仕組みをセッションの起動へ広げる |
| M-3 | ソロモードで組織の機能を登録しない (INV-03)。機能ごとの登録を、所属ドメインで振り分ける |
| M-4 | 管制の判断の付け替えと、機能ごとの指定・蒸留 (INV-05・06)。指令ブリッジ (`dots`・`muse`) を撤去。前提: Famulus に蒸留の機能が入っていること (R11) |
| M-5 | Cernere の認証を Tailscale・ブラウザ・Discord / Slack へ広げる (INV-04) |

H-1 と M-1 を先に入れ、ほかは独立に進められる。M-5 は Cernere 側の作業 (Discord / Slack の connection) が要る。H-2 は各サービスのリポジトリでの作業になる。

---

## 8. 設計レビュー

### R0 Hub と Cc の今の機能の量 (要対応)

Hub を中心に置くと、Cc に今ある機能の多く (チーム、子会社、相談、バウンティ、CDGD、委託のテンプレート、ルール・マニュアルなど) は「Hub の役割」の外になる。ソロモードで組織の機能を登録しない (§1.3) ことで一部は外れるが、組織モードでは残る。Hub へ寄せるなら、組織の機能も「Cc が自分で持つ」か「別のサービスに持たせて Hub が状態を読む」かを機能ごとに決める必要がある。この文書では決めず、Q6 とする。

**v0.2 で解決 (M10)**: Hub の役割の外の機能も Cc の実装に残す。残し方 (Hub の画面に寄せるか、今の画面のままか) は機能ごとに決める。相談は既に Cc から切り離したので、この文書の対象外。

### R0b Excubitor との重なり (確認)

Excubitor も「サービスの一覧と状態」を持つ (死活、版、起動・停止)。Hub の「サービスの状態」と画面上で重ならないよう、管制モニターでは 1 サービス 1 行にして、死活 (Excubitor から) とサービスの状態 (サービスから) を同じ行に並べる。起動・停止の操作は Excubitor のまま (Cc に操作を足さない)。

### R1 ソロモードの「サブスク運用」の範囲 (確認)

ソロモードで個人契約を使うのは、持ち主が付いて操作するセッションと、持ち主が登録した個人プロダクトだけにした (§2)。Cc の判断 (旧 dots) は M3 のとおり API かローカルにした。ソロでも個人契約に寄せたい処理 (例: 判断をソロでは Sonnet で動かす) が出たら、個人プロダクトとして 1 つずつ登録する形にする。無人で個人契約を動かす条件は [Nexus](./2026-12-14-nexus-split.md) R1 と同じ (本人が起点・本人の端末・公式の非対話モード)。

### R2 組織モードのセッションと API キー (要対応)

組織モードでは、持ち主のセッションも API キーで動く (§2)。Claude Code・Codex CLI は API キー認証で対話セッションを動かせるが、従量課金になる。

- 費用の上限と止め方は、今ある組織の予算 (org-budget) の仕組みにつなぐ。上限に達したらセッションの起動を断る。
- 組織モードで持ち主が自分の個人契約でも作業したいときは、Cc を通さず自分の端末で直接使うか、Nexus を使う。

**v0.2 で解決 (M9)**: 組織モードの Cc は持ち主のセッションを API キーで動かさず、個人の作業そのものを扱わない (CC-MODE-INV-07)。組織モードで Cc が API キーで動かすのは組織の作業のセッションだけになる。費用の上限は上の org-budget の仕組みにつなぐ。

### R3 組織モードでの残量の表示 (要対応)

Nexus N8 は「個々の残量を管理者だけが見る」。ソロでは問題ないが、組織モードで Nexus を持つメンバーが複数いると、管理者がメンバー個人の契約の使用率を見ることになる。これは 2026-12-05 のレビューの C2 (個人契約の使用率を組織に集めない) に当たる。組織モードでは、Nexus の残量を見られるのはその Nexus の持ち主本人だけにすることを勧める (Q3)。

**v0.2 で解決 (M7)**: 見られるのは、その Nexus の持ち主と、Cc の社員名簿で管理者と判断された社員。残る注意: 組織モードで Nexus を持つメンバーが増えたとき、管理者がメンバー個人の契約の使用率を見ることになる。Nexus を Cc につなぐのはメンバー本人の操作 (Nexus からの外向きの接続) なので、接続の前に「残量が管理者に見える」ことを Nexus の画面でメンバーに示し、接続をその同意とする (v0.5 の「接続しに行くことを同意とみなす」と同じ形)。Cc は残量を保存しない (Nexus NX-INV-10)。

### R4 Cernere が落ちたときの入口 (要対応)

Tailscale とブラウザも Cernere の認証にすると、Cernere が落ちたときに Cc の画面へ入れず、Cernere 自体の障害を Cc から追えない (今は S-SSO-2 で Tailscale / loopback から入れる)。案:

- (a) 本社 PC の loopback (`127.0.0.1`) からのブラウザだけ、管理トークンの入力で入れる非常口を残す。Tailscale は Cernere 必須。
- (b) 非常口を作らない。Cernere の障害は Excubitor から直す。

推奨は (a)。非常口の利用は監査に残す。

**v0.2 で解決 (M5)**: 非常口は作らない (b)。Cernere が落ちている間は Cc の画面に入れない。Cernere の障害は Excubitor から直す。Cc の画面に入れない間も、Hub の定期の読み取り・カードの催促など、人のログインが要らない処理は止めない。

### R5 ソロ ⇄ 組織の切り替え (確認)

- ソロから組織へ: ソロの間に個人契約で動いたセッションの記録 (transcript・要約) は、組織のメンバーから見える場所へ出さない。モードを記録に残し、組織モードではソロの記録を持ち主にだけ見せる。
- 組織からソロへ: 組織の機能が登録されなくなるので、進行中の委託・相談・連合の作業は止まる。起動時に進行中のものがあれば一覧を出し、起動はする (止めると持ち主が直せないため)。

### R6 Muse の扱い (確認)

dots を持ち主個人のエージェントとして扱うなら、Muse (Meta のパーソナルエージェント) も同じく持ち主個人のエージェント。Muse が Cc の指令ブリッジに残ると、組織モードで「組織の仕事を個人のエージェントに渡す」形になる (Q2)。

**v0.2 で解決 (M6)**: Muse も Nexus へ移す。Cc の指令ブリッジは撤去し、マージ後の再試遊 (`playtest`) など Muse に渡していた仕事は、Nexus の受け口へ付け替えるか、Cc 自身の判断へ移すかを M-4 で機能ごとに決める。

### R8 蒸留の記録と保存期間 (要対応、v0.2 で追加)

蒸留 (第 4.2 章) は記録が多いほど進むが、記録の入力にはカードの本文など人の発言が入り、保存期間 (本文 30 日) と人ごとの削除 (T8) がかかる。30 日で消えると、件数の少ない機能は 200 件に届かず、いつまでも `local` へ移れない。

- 一致率の計算は、期間内の記録だけで行う。届かない機能は `distill` のまま続ける (無理に移さない)。
- few-shot の例は、人の名前・ID・リンクを伏せた形で別に残す。伏せた例を長く残すことは、log-retention の保管庫の表に「蒸留の例」として足し、目的・期間・見られる人を書いてから行う。
- ソロモードでも記録は残す (持ち主 1 人の発言なので、伏せる対象は少ない)。

### R10 Corpus と口が 2 つになる (確認、v0.3 で追加)

M13 で Hub を Cc 独自にしたので、サービスは Corpus 向けのマニフェスト (`/.well-known/corpus-service.json`) と、Cc 向けの状態の口 (`/v1/hub/status`) の 2 つを持ちうる。

- 役割を分ける: Corpus は「サービスの画面を 1 か所に集める」(パネル・操作)、Cc の Hub は「今の状態と、人の判断が要るものを確かめる」(読むだけ)。Cc の状態の口に画面やパネルを足さない。
- 同じ値を 2 つの口で別々に数えて食い違わないよう、サービスの中では件数などを 1 つの関数で出し、両方の口から呼ぶ。
- Corpus を持つサービス (今は Actio) は、Corpus のマニフェストの `data` に `/v1/hub/status` を 1 件足してもよい (Corpus 側でも同じ状態を見られる)。必須にはしない。

### R11 Famulus の切り替え機と契約 (対応の方針あり、v0.3 で追加・v0.4 で更新)

Famulus の切り替え機 (`pickModel()`) は、中で Sonnet のワンショットを使ってモデルを選ぶ。Cc の判断から Famulus を呼ぶと、この Sonnet の呼び出しが Cc の処理の一部になる。

- 組織モードでは、個人契約の Sonnet (ホストの CLI ログイン) を Famulus に呼ばせない。2026-12-14 の持ち主の決定 (「動きは今のままにしてFamulusの起動オプションでソロか組織かを選べるようにして。Ccから引数とる。」) で、Famulus に起動オプション `--mode solo|org` (env `FAMULUS_MODE` でも可、既定 solo) が入った (Famulus #286)。`org` の Famulus は曖昧なときも Sonnet を呼ばず、候補の先頭で確定する。
- Cc は Famulus を起動するとき、必ず自分のモード (`CONCORDIA_MODE`) を `--mode` で渡す (組織モードなら `--mode org`)。渡さないと Famulus は solo として動くので、渡し忘れは CC-MODE-INV の違反になる。M-4 のテストで「組織モードの Cc が Famulus を `--mode org` で起動すること」を確かめる。
- 機能ごとのモデルを Famulus に任せてよいかは、Famulus のスキル `famulus-eval` (基準の LLM の判断との差分で性能を判断するテスト) の結果で持ち主が決める。Cc はこのテストを自動では動かさない。
- Famulus の会話ログ (`FAMULUS_SESSIONS_DIR`) にも判断の入力 (人の発言) が残る。R8 の保存期間と人ごとの削除を Famulus の記録にもかける。

### R9 Gen5 の表を Hub の接続先の正本にすること (確認、v0.2 で追加)

Hub の接続先を Gen5 のステップの表に従わせたので、Gen5 に乗らないサービス (例: Lictor、Memoria) の状態は Hub に出ない。Lictor のセッション、Revisor の審査と同じように、管制で見たいサービスが Gen5 の外に出てきたら、「Gen5 の表に足す」か「Hub が別の理由でつなぐもの」の表に足すかをそのつど決める。

### R7 gen5-flow の既存のモードとの関係 (確認)

`CONCORDIA_GEN5_MODE` の既定は `org`。`CONCORDIA_MODE` には既定を置かないので、今 gen5 をソロで動かしている環境は、`CONCORDIA_MODE=solo` を足さないと起動しなくなる。M-1 の配備手順に入れる。

## 9. 未決

v0.1 の Q1〜Q8 は v0.2 で決まった (冒頭の M5〜M12)。残る未決は無い。数値の既定 (蒸留の一致率の基準 200 件で 95%、`local` 後の見張りの割合 5%) は、M-4 の実装で実測を見て持ち主が直す。
