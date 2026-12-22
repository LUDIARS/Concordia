# サービス中継 (service relay)

サービス間の連携を、組ごとの共有トークンから「Cernere が発行した実行者のトークン」と「Concordia (Cc) の中継」へ置き換える設計。

- 状態: LLM が作成した設計 (draft)。持ち主の決定は §1 の 19 点まで。実装・実機の確認はしていない。
- 対象: LUDIARS のサービス。先に Gen5 のサービスと GLab-Hub を移す。
- 正本の置き場所: この文書。各サービスのリポジトリには写しを置かず、ここへリンクする。
- 関連: [Cc の役割と運用モード](../plan/2026-12-14-operating-modes.md) 第 0 章 (Cc はサービスの Hub)、[Hub の状態の口](./hub-status.md)、Corpus `spec/plan/auth-plane-consolidation.md` (固定トークンを Cernere の service token へ移す計画 P2〜P5)、Cernere `spec/feature/service-token.md`。

## 1. 持ち主の決定 (2026-12-22〜23)

発言 (原文、届いた順):

> いまサービス間連携で結構トークンを使ってるけど、これの設定がかなり無駄だと思ってる。
> サービスとCcがCrを通して接続されているとき、その接続は信頼に足るものとして サービス間のデータリレーをCcが仲介する。
> Coupusでやっているハブ構成をより言語抽象的に行う感じ。

> Exが持つ連携系のトークンとそれを使用してるサービス間接続を見直して修正する。
> 特にGen5アーキテクチャとGLab-Hubは修正する。

> いやごめんやっぱCc-Crで実行者のトークンを必須とする

> でソロ稼働でCrない時はloopback前提で無視

> Ccは全ての接続サービスの状態遷移/状態/フローを知っているステートマシーンでもある

> ちなみにハーモナイザの機能としては重要だと思うけどどう思う？
> あとサービスを一つの大きなスキルとして、ワークフローを運用するFSMみたいな装置

> 最初はGen5わーくふろーを組織の大きさに応じて回したりludellusを回したり
> 「運営エンジン」ってやつか？

> ワークフローをはじめるのはCcであってほしいよね。
> サービスがCcに何かを投げる時、それが何由来の情報なのかを管理できるようになっていてほしい。
> CcはExからサービスやアプリをキックできるから、そこにCc由来の情報を持たせてExかアプリ経由でリザルトをCcが受け取るようにする。
> 各サービスが取りうる状態と会話の型はCcにデータとして食わせるようにする。これは各サービスが管理する。
> リザルトのフォーマットをワークフローエンジンの一般的な形式とFSMに必要な情報で設計して。

> Exは指示に従い起こすだけなので、Ex-Ccの接続信頼があればCcの言うことを聞くだけでよい

> 止まっているサービスを起こすのはCcの役目
> 保存先はHo経由したKVSかPostgress

> 自動遷移は人間の判断下で行われて良いのでそれで良い

決定:

| # | 決定 | 根拠の回答 |
|---|---|---|
| D1 | 宛先は URL・サービス名・トークンではなく、意味の語彙 (主題) で指す | 「意味の語彙で指す」 |
| D2 | データの経路はサービス ⇄ Cc だけ。Cernere を経路に挟まない | 「やっぱCcだけでいいか」 |
| D3 | 実行者のトークンを必須にし、Cc が Cernere の鍵で確かめる。実行者はサービスと人の両方: 接続にはサービスのトークン、人が起こした操作にはその人のトークン。人のいない自動処理はサービスのトークンだけで通す | 3 つ目の発言と「サービスと人の両方」。途中の「Excubitor で確かめる」は取り下げ |
| D4 | 利用者本人の Cernere の委譲と opt-out の判定は残す | 「本人の委譲は残す」 |
| D5 | 中継は本社の Cc 本体プロセスで動かす。AWS の GLab-Hub も本社へ繋ぐ | 「本社の Concordia 本体」 |
| D6 | Excubitor が持つ連携用トークンとそれを使う接続を直す。Gen5 と GLab-Hub を優先する | 2 つ目の発言 |
| D7 | ソロで動かしていて Cernere が無いときは、loopback を前提にトークンを求めない | 4 つ目の発言 |
| D8 | Cc は中継に繋がる全サービスの状態・状態遷移・フローを知る状態機械でもある | 5 つ目の発言 |
| D9 | サービスを 1 つの大きなスキルとして扱い、Cc はワークフローを運用する FSM の装置になる。この機能はハーモナイザ (Cc) の中心に置く | 6 つ目の発言 |
| D10 | この装置を「運営エンジン」と呼ぶ。最初に回すのは、組織の大きさに合わせた Gen5 のワークフローと、Ludellus | 7 つ目の発言 |
| D11 | ワークフローを始めるのは Cc。サービスは始めない | 8 つ目の発言 |
| D12 | サービスが Cc に投げるものは、何に由来するかを Cc が管理できる形にする | 8 つ目の発言 |
| D13 | Cc が Excubitor 経由でサービスやアプリを起こすとき、Cc 由来の情報を持たせる。リザルトは Excubitor かアプリを経由して Cc が受け取る | 8 つ目の発言 |
| D14 | 各サービスが取りうる状態と会話の型は、データとして Cc に渡す。管理するのは各サービス | 8 つ目の発言 |
| D15 | リザルトの形は、ワークフローエンジンの一般的な項目と、FSM を進めるのに要る項目で作る | 8 つ目の発言 |
| D16 | Excubitor は Cc の指示どおりに起こすだけ。Excubitor と Cc の接続の信頼があれば足りる。Excubitor を中継の当事者にしない | 9 つ目の発言 |
| D17 | 止まっているサービスを起こすのは Cc の役目 | 10 個目の発言 |
| D18 | 保存先は Horreum (Ho) を経由した KVS か PostgreSQL | 10 個目の発言 |
| D19 | 自動の遷移は人の判断の下で行う。Cc が自分で進められないときは人に渡す、という今の形でよい | 11 個目の発言 |

## 2. 今の形と直す理由

Excubitor の Vault と runtime-config は、サービスの組ごとに共有秘密を 1 本ずつ配っている (2026-12-22 に名前と紐付けだけを確認。値は読んでいない)。

| 秘密 | 使う組 | 用途 |
|---|---|---|
| `CONFLUX_HOOK_TOKEN` | Cc ⇄ Conflux | Gen5 の潮流・ビルド・統合の通知 |
| `actioChatSharedSecret` / `ACTIO_CHAT_SHARED_SECRET` | Cc ⇄ Actio | チャットの配送 |
| `actioTaskBindings[].tokenEnv` | Cc → Actio | タスクの投入 |
| `DISCUTERE_PERSONA_BRIDGE_TOKEN` と署名鍵の対 | Cernere・Discutere・Voluptas | 感想と議論の受け渡し |
| `VOLUPTAS_AI_PLAYTEST_TOKEN` | Cc → Voluptas | AI プレイテストの保存 |
| `GLAB_AEDILIS_CONTEXT_SECRET` | GLab-Hub ⇄ Aedilis | 所属の宣言の HMAC |
| `ORBIS_VINCULUM_TOKEN` | Cc ⇄ Orbis | ブラウザ操作 |

Cc の DB にも受け口ごとの鍵がある (Revisor の workflow token、Tabula の取り込み、プレイテストの受け口、Excubitor からの通知、Discord・LINE の中継先ごとのトークン)。[Hub の状態の口](./hub-status.md) も「サービスごとの鍵 1 本」を前提にしていた。

組が増えるたびに、人が乱数を作り、両側に同じ値を入れ、片方だけ替えると連携が止まる。

人が入れる秘密を無くす部品は既にある。

- Excubitor の `cernere_launch_credentials` は、起動のたびに Cernere の project 資格を発行して子プロセスへ渡す。GLab-Hub・Aedilis・Discutere・Voluptas などは使っている。Cc・Conflux・Actio・Revisor・Ingenium・Anatomia・Augur は使っていない。
- Cernere の service token (`POST /api/auth/service-token`) は、その資格から、宛先 (`aud`) を 1 つに絞った 15 分の署名付きトークンを発行する。受け側は Cernere の公開鍵で検証できる。

足りないのは、宛先ごとに URL・ヘッダ・受理条件を組で書いている部分で、ここを Cc の中継に寄せる。

## 3. 役割

| 役 | 受け持つこと | 受け持たないこと |
|---|---|---|
| Cernere | サービスと人の身元の正本。service token と本人の委譲の発行、公開鍵、opt-out | データを運ばない (D2) |
| Excubitor | 起動時に Cernere の project 資格を発行して渡す。各サービスの宣言の集積 (catalog)。Cc の指示どおりにサービスとアプリを起こす (§6.9) | 身元を自分で証明しない。中継に繋がない。由来とリザルトを判断しない |
| Cc | 中継。トークンを Cernere の鍵で確かめ、主題から届け先を決め、運び、監査を残す。繋がる全サービスの状態と、サービスをまたぐフローの現在地を持つ (§6) | `body` を解釈しない。サービスの状態を書き換えない。トークンを保存しない |
| 各サービス | 自分が出す・受ける主題と、自分の状態機械の宣言。自分の状態の正本。受けた要求の業務上の認可 | 相手の場所・相手ごとの鍵を持たない |

## 4. 実行者のトークン

### 4.1 サービス (接続)

1. サービスは Excubitor から受け取った project 資格で、Cernere に `target_project_key = concordia` の service token を発行させる。
2. サービスは Cc の中継口 (WebSocket `/v1/relay/ws`) に 1 本だけ繋ぎ、そのトークンを `identify` で渡す。宛先は Excubitor が注入する `CONCORDIA_URL`。
3. Cc は Cernere の公開鍵で、署名・`kind: service`・期限・`aud` が自分であること・`scope` に `concordia-relay:connect` があることを確かめる。通った接続は `sub` のサービスとして扱う。
4. トークンは 15 分で切れる。サービスは期限の前に `renew` で新しいトークンを渡す。期限を過ぎた接続は Cc が切る。
5. Cc も、自分の service token (`aud` = 相手のサービス) を `ready` で渡す。サービスは同じ方法で Cc を確かめる。

`aud` を Cc に絞ったトークンなので、Cc がそれを使って他のサービスや Cernere の project の口を呼ぶことはできない。

### 4.2 人 (操作)

- 人が起こした操作を運ぶフレームは、その人の Cernere の委譲トークンを `onBehalfOf.delegation` に載せる。
- Cc は署名・期限・`aud` が届け先のサービスであることを確かめてから運ぶ。合わなければ運ばない。
- 受け側は今までどおり Cernere で委譲と opt-out を確かめる (D4)。Cc の確認は受け側の確認の代わりにならない。
- 人のいない自動処理 (Gen5 の通知、巡回、ビルドの結果など) は `onBehalfOf` を付けず、接続のサービスが実行者になる。
- 主題が人の操作か自動処理かは、答える側の宣言で決める (§5 の `actor`)。

### 4.3 ソロで Cernere が無いとき (D7)

運用モードがソロで、かつ Cernere の接続設定 (`CERNERE_URL` と project 資格) が無いときだけ、次の形で動かす。

- 中継口は loopback の接続だけを受ける。それ以外は断る。
- `identify` はトークンなしで `code` だけを受け、Excubitor の catalog にある `code` ならそのサービスとして扱う。
- `onBehalfOf` は求めず、付いていても確かめずに運ぶ。実行者はソロの持ち主とみなす。
- 起動時のログと `/v1/relay/status` に、トークンを確かめていないことを出す。

Cernere の設定があるのに届かない・鍵を取れないときは、この形に落とさず接続を断る。組織モードでは Cernere の設定が無ければ中継口を開かない。

## 5. 意味の語彙と宣言

主題は「何のデータか」を表す語で、サービス名・URL・環境の名前を含まない。

- 形: `<もの>.<こと>`。小文字の英数字とハイフン、ドット区切りで 2〜4 節。例: `tide.closed`、`sprint.task.create`、`playtest.review.posted`、`service.status`。
- 送り手はフレームに主題だけを書く。どのサービスへ届くかは Cc が宣言から決める。
- 誰が出したかは接続の身元 (`from`) で分かるので、主題に出所の接頭辞 (`cf:` など) を付けない。Gen5 のシグナル (`source:kind`) は、Cc が `from` と主題から作る。

宣言は各サービスの `excubitor.catalog.yaml` に置く。Excubitor が集積し、Cc が読む。

```yaml
services:
  - code: aedilis
    relay:
      answers:                          # 尋ねられて答える主題
        - subject: facility.booking.create
          actor: person                 # 人のトークンが要る (§4.2)。省略時は service
        - subject: facility.list
      asks: [identity.role]             # 尋ねる主題
      tells: [facility.booking.changed] # 出す知らせ
      hears: [merge.observed]           # 受ける知らせ
```

- ある主題に答えるサービスは 1 つだけ。2 つ以上が `answers` に書いた主題は、どちらへも運ばない (`ambiguous_provider`)。
- 知らせは、`tells` に書いた送り手から、`hears` に書いた全員へ届く。
- 語彙の一覧は宣言の和集合で、別の台帳は持たない。
- catalog の `code` と Cernere の `sub` (`storage_slug`) の対応は、catalog の `cernere_launch_credentials.target_project` で引く。

## 6. 状態機械とフロー (D8)

Cc は運ぶだけでなく、繋がる全サービスが今どの状態にあり、次にどこへ進めるかを知っている。知る材料は、宣言と、運んだ知らせの主題と、キックの結果 (§6.7 のリザルトの `body` 以外の項目)。`body` は読まない。

### 6.1 サービスの状態機械

各サービスは、自分が持つ「もの」ごとに状態と遷移を catalog に宣言する。遷移のきっかけは、そのサービスが出す知らせ (`tells`) の主題。

```yaml
services:
  - code: conflux
    relay:
      tells: [tide.opened, tide.closed, tide.adopted]
      machines:
        - of: tide                       # もの
          states: [open, closed, adopted]
          initial: open
          transitions:
            - { on: tide.closed,  from: [open],   to: closed }
            - { on: tide.adopted, from: [closed], to: adopted }
            - { on: tide.opened,  from: [closed], to: open }
```

- 状態機械に結び付く知らせは、フレームの `entity` に「どの個体か」の ID を載せる (`body` の外)。Cc は `from`・主題・`entity` だけで遷移を追う。
- 状態の正本はサービス。Cc が持つのは、知らせから組み立てた写し。Cc からサービスの状態を書き換えない。
- サービスは繋いだ直後に、今ある個体と状態の一覧を `state` フレームで送る。Cc はそれで写しを作り直す。
- 宣言に無い遷移の主題は運ばない (`not_declared`)。宣言にあるが、Cc の写しの今の状態からは進めない遷移が届いたら、運んだうえで食い違いとして記録し、そのサービスに `state` の送り直しを求める。

### 6.2 フロー

サービスをまたぐ流れは、主題の並びとして Cc が持つ。最初のフローは Gen5 の 8 ステップで、今 `src/gen5-flow/domain/steps.ts` にあるステップとシグナルの表を、中継の主題で書き直す。

- フローのステップは「どの主題が届いたら進むか」と「何分動かなければ滞留か」を持つ。出所の接頭辞は持たず、どのサービスが出すかは宣言から決まる。
- フローの定義は、その流れを所有するドメインが持つ (Gen5 は Cc の `gen5-flow`)。
- Cc は、フローごとの現在のステップと、各サービスの状態を `/v1/relay/state` で見せる。[Hub の状態の口](./hub-status.md) の `service.status` は、サービスが自分で答える要約で、こちらと併せて管制モニターに出す。
- 次に進めるステップが分かっているので、Cc は「待っているサービス」と「止めているサービス」を名指しできる。進めるための操作は、そのサービスへの `ask` で行い、Cc が代わりに状態を進めない。

### 6.3 運営エンジン: サービスはスキル、フローは FSM が運用する (D9・D10)

§6.1・§6.2 は Cc が状態を「知る」ところまで。D9 で、Cc はフローを「運用する」装置になる。この装置を運営エンジンと呼ぶ (D10)。

**サービス = 1 つの大きなスキル。** サービスの宣言 (§5 の `answers`・`tells`、§6.1 の `machines`) に、人と AI が読む説明を足したものを、そのサービスのスキルとして扱う。

```yaml
services:
  - code: conflux
    relay:
      skill:
        summary: 試作の流れ (潮流) を開閉し、採否を決める
      answers:
        - subject: tide.close
          does: 潮流を閉じて採否の判定に進める
          needs: { tide: 潮流の ID }
```

- スキルの「できること」は `answers`、「起きること」は `tells`、「今どうなっているか」は `machines`。別のスキル定義ファイルは作らない。
- Cc のセッション (AI) は、サービスごとの API・URL・トークンを知らずに、主題でサービスを使う。使えるスキルの一覧は Cc が宣言から作って見せる。
- AI が `ask` を出すときの実行者は、そのセッションを起こした人 (§4.2)。人のいない自動起動は Cc のサービスのトークンで出し、`actor: person` の主題は使えない。

**フロー = FSM。** フローは、状態・遷移・状態に入ったときの動作を宣言したもので、Cc がそれを 1 つずつ進める。

```yaml
flow: gen5
states:
  - id: tide-open
    on: { tide.closed: tide-judged }          # この知らせが届いたら次へ
    stalledAfterMinutes: 1440
  - id: tide-judged
    enter: { ask: sprint.task.create }         # 入ったときに出す ask
    result: { created: sprint-running }        # 返ってきた結論で次へ (§6.8)
  - id: human-adoption
    enter: { ask: tide.adopt, actor: person }  # 人のトークンが要る → 人の判断待ち
```

- 状態に入ったときの動作は `ask` を 1 つ出すことだけ。分岐は、返ってきたリザルトの終わり方と結論 (§6.8) と、届いた知らせの主題で決める。スクリプト・条件式・ループは持たない。
- `actor: person` の動作は、Cc が自分では出せない。その状態でフローを止め、管制カードを出して人の操作を待つ。人のトークンが要るステップが、そのまま「人の判断待ち」になる。
- Cc が出すのは `ask` まで。サービスの状態を進めるのはサービス自身で、Cc は返ってきた知らせで写しとフローを進める (CC-RELAY-INV-10 のまま)。
- 結果が分からない `ask` (`unknown_outcome`) で次の状態へ進めない。フローをその状態に留め、サービスの `state` を読み直す。
- 今の Gen5 の送り手 (`src/gen5-flow/application/driver.ts`) は、この FSM を手で書いたものに当たる。宣言へ書き直し、同じ判定になることを確かめてから置き換える。

**組織の大きさに合わせて回す (D10)。** フローの定義は 1 つで、回し方だけを運用の構えで変える。

- 人の判断の状態は、人の名前ではなく役 (`role`) を書く。例: `enter: { ask: tide.adopt, actor: person, role: 採否を決める人 }`。
- 役を誰が受けるかは Cc の社員名簿で決める。ソロでは全部の役が持ち主 1 人になり、組織では役ごとの担当へ管制カードが行く。
- 同時に回すフローの数と、同じ人が続けて受けてよい役 (実装した人が審査もしてよいか、など) は、構え (ソロ / 少人数 / 組織) ごとの設定にする。フローの定義には書かない。
- 最初に回すフロー: Gen5 のワークフロー (今の 8 ステップ) と、Ludellus の運用。Ludellus のフローの中身は未定義で、この文書では決めない。

### 6.4 始めるのは Cc: フローの個体 (D11)

フローを 1 回まわしたものを「個体 (run)」と呼ぶ。個体を作るのは Cc だけ。

- 始めるきっかけは 3 つ: 人の操作 (管制・Discord・Cc のセッション)、Cc の予定、サービスの知らせ。サービスは「起きたこと」を知らせるだけで、始めるかどうかはフローの定義と構えで Cc が決める。サービスが個体を作る主題 (`flow.start` のようなもの) は作らない。
- 個体の ID (`run`) は Cc が振る。サービスは振らない。

```yaml
flow: gen5
start:
  on: [playtest.review.posted]   # この知らせが届いたら Cc が始める
  by: [person, schedule]         # 人の操作と予定でも始められる
  once: entity                   # 同じ entity で進行中の個体があれば、もう 1 つ始めない
states:
  - id: adopted
    end: completed               # 終わり。completed / failed / cancelled
```

個体が持つもの:

| 項目 | 中身 |
|---|---|
| `run` | 個体の ID。Cc が振る |
| `flow`, `rev` | フローの名前と定義の版。個体は始めたときの版で最後まで回す |
| `startedBy` | 始めたきっかけの由来 (§6.5) |
| `state` | 今の状態 (フローの `states` の `id`) |
| `status` | `running` / `waiting_person` / `blocked` / `paused` / `completed` / `failed` / `cancelled` |
| `bindings` | この個体に結び付いたサービスの個体 (`of` と `entity`)。リザルトと知らせをこの個体へ届けるのに使う |
| `refs` | 後の状態へ渡す参照値 (§6.7)。名前付きの短い文字列 |

- 個体・キックの台帳・受け取ったリザルトは、保存してから次へ進める。Cc が再起動しても、保存した状態から続ける。
- 自動の遷移は人の判断の下で行う (D19)。中止・一時停止・再開は、人が管制からいつでも行える。中止は、終わっていないキックへ `cancel` を送ってから `cancelled` にする。
- `blocked` は、Cc が自分では進められない状態: リザルトの行き先が定義に無い、リザルトが宣言と合わない、結果が分からない。管制カードを出して人を待つ。人は「同じキックを出し直す」「定義にある行き先を選んで進める」「中止する」から選ぶ。Cc は選ばれるまで進めない。

保存先は Horreum を経由した PostgreSQL か KVS (D18)。Cc から DB と KVS へ直に繋がず、Horreum に登録した名前付きの文で読み書きする。

| もの | 保存先 | 理由 |
|---|---|---|
| 個体、キックの台帳、リザルト、届け待ちの `tell` と重複を除く値 | PostgreSQL | Cc の再起動のあとも続けるため |
| 状態の写し、接続の様子など、作り直せるもの | KVS | 管制の PC の KVS はメモリだけ。失っても `state` の送り直しと PostgreSQL から作り直せるものに限る |

Horreum は設計 v0.3 で、実装はこれから (Horreum の README、2026-12-23 に確認)。

### 6.5 由来とキックの台帳 (D12)

Cc が外へ出す 1 回の働きかけを「キック」と呼ぶ。運営エンジンの動作の `ask` も、Cc のセッションが出す `ask` も、サービスどうしの `ask` を Cc が運ぶときも、Cc がキックの ID (`kick`) を振り、台帳に 1 行残す。

台帳の 1 行: `kick`、根 (`root`: 最初の由来)、親 (`parent`: このキックを生んだキック)、`from`、届け先、主題、個体の `run`・状態・`attempt`、冪等キー (`idem`)、期限、今の `status`。`body` は残さない。

サービスが Cc へ投げるもの (`ask`・`tell`・`result`) には、必ず由来 (`origin`) を付ける。

| `origin.by` | 意味 | 付ける側 | Cc の確かめ方 |
|---|---|---|---|
| `flow` | 運営エンジンのフローが出した | Cc | 自分で付ける |
| `session` | Cc のセッション (AI・人) が出した | Cc | 自分で付ける |
| `kick` | Cc から届いたキックを受けて起きた。`kick` に元の ID | サービス | そのキックがそのサービスへ届いたものかを台帳で見る |
| `person` | そのサービスの画面で人が起こした | サービス | `ask` は本人の委譲 (§4.2)。`tell`・`result` は申告のまま記録する |
| `service` | サービス自身の自動処理 (定期実行など) | サービス | 申告のまま記録する |
| `external` | 中継の外から来たものを持ち込んだ (webhook など。`via` に種類) | サービス | 申告のまま記録する |

- Cc からサービスへ届く `ask` の由来: `{ by, kick, idem, attempt, deadline, run?, flow?, state? }`。`run` などはサービスが自分のログに残すためのもので、返すときに要るのは `kick` だけ。
- サービスが `run` や状態を書いて返しても Cc は使わない。`kick` から台帳で引く。サービスは個体を名乗れない。
- `by: kick` の `ask` を運ぶとき、新しいキックの親を元のキックにし、根を引き継ぐ。これで「この知らせは、どの個体のどの状態の、どのキックから始まったか」を辿れる。
- 由来が無いものは `origin_required`、台帳と合わない `by: kick` は `origin_rejected` で返し、運ばない。
- `kick` は秘密ではない。身元はサービスのトークン (§4.1) が示し、`kick` は「何への返事か」を示すだけ。
- 辿る口: `GET /v1/relay/runs`、`GET /v1/relay/runs/:run` (状態・履歴・終わっていないキック)、`GET /v1/relay/kicks/:kick` (根・親子・結果)。

### 6.6 会話の型 (D14)

サービスが取りうる状態 (§6.1 の `machines`) と、主題ごとのやり取りの形 (会話の型) は、データとして Cc に渡す。書くのも直すのも各サービス。Cc のコードにサービスごとの分岐を書かない。

```yaml
services:
  - code: actio
    relay:
      answers:
        - subject: sprint.task.create
          does: スプリントのタスクを 1 つ作る
          mode: reply
          needs: { sprint: スプリントの ID, source: 元になった個体の ID }
          outcomes:
            created:   { gives: [task], touches: [{ of: sprint.task, state: open }] }
            duplicate: { gives: [task] }
          errors: [invalid_input, precondition, unavailable]
          idempotent: true
          timeoutSeconds: 10
```

| 項目 | 中身 |
|---|---|
| `mode` | `reply` = その場で終わりまで答える / `job` = `accepted` を答え、終わりは `result` で送る |
| `via` | 届け方。`relay` (既定) = 繋がっている相手へ届ける / `launch` = Excubitor が起動して渡す (§6.9) |
| `report` | `via: launch` のとき、リザルトを出す者。`self` / `excubitor` (§6.9) |
| `needs` | 受け取る参照値の名前。`ask` の `args` に載る |
| `outcomes` | 成功したときの結論の名前。結論ごとに、渡す参照値 (`gives`) と、作る・動かす個体 (`touches`: `of` と入る `state`) |
| `errors` | 返しうる失敗の種別 (§6.7) |
| `idempotent` | 同じ冪等キー (`idem`) が 2 回届いても 1 回分だけ行うか |
| `timeoutSeconds` | `job` の終わりまでの制限時間。`reply` では答えの期限 |
| `heartbeatSeconds` | `job` が途中経過 (`running`) を送る間隔。空けば Cc は滞留と見る |
| `cancellable` | `cancel` を受けられるか |
| `actor` | `person` なら人のトークンが要る (§4.2) |

- 置き場所は各サービスのリポの catalog (§5 と同じ `relay:`)。Excubitor が集めて Cc へ渡すので、Cc はサービスが止まっていても型を知っていて、フローを始める前に検査できる。
- サービスは `identify` に、自分が組み込んでいる宣言の版 (`declRev`: 宣言の内容のハッシュ) を載せる。Cc が持つ版と違えば、食い違いとして `/v1/relay/status` に出す。
- フローを読み込むとき、Cc は定義を宣言と突き合わせる。
  - `ask` の主題に答えるサービスがある。
  - `with` の名前が型の `needs` にあり、前の状態の `gives` か開始時の値で埋まる。
  - `result` に書いた名前が、型の `outcomes` か終わり方 (`succeeded` / `failed` / `cancelled` / `timed_out`) にある。
  - `on` の主題を誰かが `tells` に書いている。
  - どの状態にも辿り着けて、終わりの状態がある。
- 突き合わせを通らない定義では個体を始めない。理由を管制に出す。

### 6.7 リザルト (D15)

キックの結果の形は 1 つ。その場の答え (`answer`) も、あとから届く終わり (`result`) も、Excubitor 経由で届くもの (§6.9) も同じ項目を使う。

項目は 2 組。ワークフローエンジンが共通して持つもの (終わり方、エラーの種別と再試行の可否、出力、試行の回数、時刻、重複を除く ID) と、FSM を進めるのに要るもの (何への結果か、仕事の結論、個体と状態、次へ渡す参照値)。

成功:

```json
{
  "type": "result",
  "id": "res_01JF8Z",
  "origin": { "by": "kick", "kick": "kick_01JF8Y" },
  "status": "succeeded",
  "outcome": "created",
  "entities": [{ "of": "sprint.task", "entity": "T-123", "state": "open" }],
  "refs": { "task": "T-123" },
  "attempt": 1,
  "startedAt": "2026-12-23T01:02:03Z",
  "finishedAt": "2026-12-23T01:02:04Z",
  "body": {}
}
```

失敗:

```json
{
  "type": "result",
  "id": "res_01JF90",
  "origin": { "by": "kick", "kick": "kick_01JF8Y" },
  "status": "failed",
  "error": { "kind": "unavailable", "retryable": true, "retryAfterMs": 30000, "message": "DB に繋がらない" },
  "attempt": 1,
  "startedAt": "2026-12-23T01:02:03Z",
  "finishedAt": "2026-12-23T01:02:04Z"
}
```

| 項目 | 必須 | 中身 | 何に使うか |
|---|---|---|---|
| `id` | ○ | リザルトの ID。出す側が振る。同じ `id` は 1 回だけ受ける | 重複の除去 |
| `origin.kick` | ○ | どのキックの結果か | 個体・状態・試行を台帳で引く |
| `status` | ○ | 実行の終わり方 (下の表) | 再試行と行き先 |
| `outcome` | 成功で、型に `outcomes` があるとき ○ | 仕事の結論。型の `outcomes` の名前 | FSM の分岐 |
| `entities` | | 作った・動かした個体と今の状態。`state` は `machines` の状態 | 個体との結び付け、状態の写し |
| `refs` | | 後の状態へ渡す参照値。型の `gives` の名前 | 次の `ask` の `args` |
| `error` | 失敗のとき ○ | `kind`、`retryable`、`retryAfterMs?`、`exitCode?`、`message?` | 再試行と行き先、人への表示 |
| `progress` | | `running` のときの進み具合。`{ done, total?, note? }` | 表示 |
| `attempt` | ○ | 何回目の試行への結果か。届いた `origin.attempt` をそのまま返す | 古い試行の結果を捨てる |
| `startedAt`, `finishedAt` | 終わりで ○ | 実行した側の時刻 (UTC) | 計測、滞留の判定 |
| `body` | | 頼んだ側が読む中身。Cc は読まない | 頼んだサービス |

Cc が受け取ったときに足すもの (サービスは書かない): `from` (出したサービス)、`receivedAt`、台帳から引いた `run`・状態・`root`。

`status`:

| 値 | 終わりか | 意味 |
|---|---|---|
| `accepted` | いいえ | 受け付けた。終わりは `result` で送る (`mode: job`) |
| `running` | いいえ | 途中経過 |
| `succeeded` | はい | 仕事をやり終えた |
| `failed` | はい | できなかった。`error` が付く |
| `cancelled` | はい | `cancel` を受けて止めた |
| `timed_out` | はい | 実行した側が、自分の制限時間で打ち切った |

- 期限までに終わりが届かないことは、リザルトではなく Cc の台帳の `unknown`。サービスが `timed_out` と言えるのは、自分で打ち切ったと分かっているときだけ。
- 1 つのキックの終わりは 1 つ。最初に届いた終わりを採る。あとから届いた終わりは記録だけして、フローを進めない。

`error.kind`:

| 値 | 意味 | 出し直し |
|---|---|---|
| `invalid_input` | `args` か `body` が型に合わない | しない |
| `precondition` | 個体の状態が合わない (もう閉じている、など) | しない |
| `denied` | 実行者に権限が無い | しない |
| `not_found` | 指した個体が無い | しない |
| `conflict` | 同時の操作とぶつかった | `retryable` による |
| `unavailable` | 一時的に動けない (依存先が落ちている、など) | `retryable` による |
| `rate_limited` | 回数の上限 | `retryAfterMs` のあと |
| `internal` | 受け側の不具合 | しない |
| `launch_failed` | Excubitor が起動できなかった | `retryable` による |
| `exited` | 起動したプロセスが結果を出さずに終わった。`exitCode` が付く | しない |

- `retryable: true` は「仕事は起きていない。同じ冪等キーでもう一度出してよい」という受け側の約束。
- `message` は人が読む短い文 (500 字まで)。管制カードと監査に出るので、個人の情報と秘密を入れない。
- `args` と `refs` の値は ID と短い名前だけ (1 つ 256 文字、合わせて 4 KiB まで)。本文・個人の情報・秘密は `body` に入れる。

### 6.8 リザルトで状態を進める

```yaml
- id: tide-judged
  enter:
    ask: sprint.task.create
    with: { sprint: sprint, source: tide }   # 型の needs ← 個体の refs
  result:
    created: sprint-running                  # 結論の名前
    duplicate: sprint-running
    failed: tide-judged-stopped              # 終わり方の名前
  retry: { max: 2, backoffSeconds: 30 }
  on: { tide.opened: tide-open }             # 知らせでも進める
```

Cc がリザルトを受けたときの順:

1. `origin.kick` を台帳で引く。台帳に無い、または出したサービスがそのキックの届け先でないものは `result_rejected` で返す。Excubitor 経由で届いた結果ファイル (§6.9) も、Cc が同じ確かめをする。
2. そのキックがもう終わっている、または `attempt` が今の試行より古いものは、記録だけする。
3. 型と突き合わせる: `outcome` が `outcomes` にあるか、`refs` の名前が `gives` にあるか、`entities` の `of` と `state` が `machines` にあるか。合わなければ個体を `blocked` にする。
4. `entities` を個体の `bindings` に足し、状態の写しを更新する。`refs` を個体の `refs` に足す。
5. `accepted` と `running` は台帳を更新するだけ。
6. `succeeded` は、`result` に書いた結論の名前の行き先へ進む。`outcome` が無ければ `succeeded` の行き先へ進む。
7. `failed` で `error.retryable` が真、かつ `retry` の回数が残っていれば、`retryAfterMs` と `backoffSeconds` の長い方を待ち、`attempt` を 1 つ増やした新しいキックを同じ冪等キーで出す。
8. それ以外の終わりは、終わり方の名前 (`failed` / `cancelled` / `timed_out`) の行き先へ進む。
9. 行き先が定義に無ければ `blocked`。

- 知らせ (`tell`) は、`entity` が個体の `bindings` にあれば、その個体の今の状態の `on` で進める。どの個体にも結び付かず、フローの `start.on` にある主題なら、Cc が新しい個体を始める (§6.4)。
- リザルトの `entities` は状態の報告でもある。知らせと同じく、写しの今の状態から進めない遷移なら食い違いとして記録し、`resync` を求める (§6.1)。
- 結果が分からないキック (`unknown`) を Cc は自分で出し直さない。個体を `blocked` にして人に見せる (CC-RELAY-INV-07・13 のまま)。

### 6.9 Excubitor 経由のキック (D13・D16・D17)

サービスやアプリを起こすと決めるのは Cc で、手を動かすのは Excubitor。Excubitor は Cc の指示どおりに起こすだけ (D16)。

- Excubitor は中継に繋がない。実行者のトークンも会話の型も持たない。Cc と Excubitor の間は、今ある接続の信頼 (同じ PC の loopback) をそのまま使う。
- Excubitor は由来もリザルトも判断しない。Cc から渡されたものを起動するプロセスへ渡し、見たことと結果ファイルをそのまま Cc へ返す。確かめるのも、リザルトとして受けるのも Cc。
- 他の拠点での起動は、本社の Excubitor が拠点メッシュで頼む。Cc が話す相手は本社の Excubitor だけ。

Cc が起こす場面は 2 つ。

| 場面 | Cc がすること |
|---|---|
| 届け先の常駐サービスが止まっている (D17) | Excubitor に起動を指示し、そのサービスが中継に繋いでから `ask` を届ける。フローに起動の状態は書かない |
| `via: launch` の主題 (1 回きりの実行) | Excubitor に、由来と `args` を付けて起動を指示する |

止まっているサービスを起こして届けるとき:

- `ask` の期限は、相手が繋がった時点から数える。起動を待つ上限 (既定 120 秒) までに繋がらなければ `provider_offline` を返す。
- Excubitor が起動を断ったとき (無効にしてあるサービス、など) も `provider_offline` を返す。
- 同じサービスへの起動の指示は、進行中のものがあれば重ねない。

`via: launch` の届け方は、起動される側のサービスが会話の型に書く。

```yaml
services:
  - code: ingenium
    relay:
      answers:
        - subject: autoplay.run
          does: ビルドを 1 回オートプレイする
          mode: job
          via: launch
          report: excubitor
          needs: { game: ゲームの ID, build: ビルドの ID }
          outcomes:
            cleared: { gives: [playlog] }
            stuck:   { gives: [playlog] }
          timeoutSeconds: 3600
```

- フローには `ask: autoplay.run` とだけ書く。Excubitor もサービス名も書かない (D1)。
- Cc は Excubitor に、起動するサービスと、キックの由来と `args` を渡す。
- Excubitor は、渡されたものを起動するプロセスに環境変数で渡す。
  - `CONCORDIA_ORIGIN`: キックの `{ kick, idem, attempt, deadline, run, flow, state, args }` の JSON。トークンは入れない。
  - `CONCORDIA_RESULT_FILE`: 中継に繋がないアプリが、終わる前に §6.7 の形のリザルトを書くファイルのパス。起動ごとに別で、起動したユーザーだけが読める。
- `via: launch` の主題に `body` は付けられない。渡せるのは `args` だけ。

リザルトの戻り方は、型の `report` で決まる。

| `report` | 戻り方 | 使う場面 |
|---|---|---|
| `self` (アプリ経由) | 起動されたものが中継に繋ぎ、`origin.kick` に渡されたキックを入れて `result` を出す | 中継の部品を持つサービス |
| `excubitor` (Excubitor 経由) | アプリが `CONCORDIA_RESULT_FILE` に書いたリザルトを、Excubitor がプロセスの終了のあとに、終了コードと一緒にそのまま Cc へ返す | 中継に繋がないアプリ (ゲーム、CLI、native の実行ファイル) |

- Excubitor が Cc へ返すのは 3 つ: 起動できたか、プロセスの終了 (終了コードと、Cc の指示で止めたか)、結果ファイルの中身。結果ファイルは読まず、変えない。
- 結果ファイルが無いとき、Cc が Excubitor の報告からリザルトを作る: 起動できなかった → `failed` + `launch_failed`、終了コード 0 → `succeeded` (結論なし)、0 以外 → `failed` + `exited`。型に `outcomes` があるのに結論が無ければ、§6.8 の 3 で `blocked` になる。
- `report: self` でも、Excubitor はプロセスの終了を Cc へ返す。起動されたものの終わりが先に届いていれば、Cc は記録だけする (終わりは最初の 1 つ)。

今の Excubitor の制御の口 (`POST /api/v1/services/:code/control`) が受けるのは `action` (`start` / `stop` / `restart`) だけで、起動するプロセスに渡す環境変数は `EXCUBITOR_*` だけ。由来と `args` を受けて渡す部分と、終了と結果ファイルを Cc へ返す部分は Excubitor に足す (§11)。Excubitor から Cc への今の通知は loopback で、共有の `x-excubitor-token` は設定があるときだけ載る。人が管制から行う起動・停止も同じ口を使う。

## 7. フレーム

1 フレーム 1 つの JSON。上限 256 KiB。

| 向き | `type` | 主な項目 | 意味 |
|---|---|---|---|
| Cc → サービス | `hello` | `v` | 接続の直後 |
| サービス → Cc | `identify` | `token` (ソロで Cernere が無いときは `code`)、`declRev` | サービスのトークン (§4.1) と、組み込んでいる宣言の版 (§6.6) |
| Cc → サービス | `ready` | `code`, `token`, `answers`, `asks`, `tells`, `hears` | Cc のトークンと、Cc が受け付けた宣言 |
| サービス → Cc | `renew` | `token` | 期限の前の差し替え |
| サービス → Cc | `ask` | `id`, `subject`, `origin`, `args?`, `body?`, `onBehalfOf?`, `deadlineMs?` | 尋ねる。`args` は型の `needs` の参照値 |
| Cc → サービス | `ask` | 上と同じ + `from`。`origin` は Cc が `kick`・`idem`・`attempt`・`deadline` を入れたもの (§6.5) | 答える側へ届ける |
| サービス → Cc → サービス | `answer` | `id` (`ask` の `id`) + リザルトの項目 (§6.7) | その場の答え。`mode: job` の主題は `accepted` を答える |
| サービス → Cc (→ 頼んだサービス) | `result` | リザルトの項目 (§6.7) | あとから届く終わりと途中経過。頼んだ側がサービスなら、Cc がそこへ届ける |
| Cc → サービス | `cancel` | `kick` | 止めてほしい。返事は `result` (`cancelled` か、先に着いた終わり) |
| サービス → Cc | `state` | `machines: [{ of, entities: [{ entity, state }] }]` | 今ある個体と状態の一覧 (§6.1)。繋いだ直後と、Cc に求められたとき |
| サービス → Cc | `tell` | `id`, `subject`, `key`, `origin`, `entity?`, `body` | 知らせる。`key` は重複を除くための値。`entity` は状態機械の個体 |
| Cc → サービス | `tell` | 上と同じ + `from` | 聞く側へ届ける |
| 双方 | `ack` | `id` | `tell`・`result` を受け取った |
| Cc → サービス | `resync` | `of?` | `state` の送り直しを求める |
| Cc → サービス | `error` | `id?`, `code`, `message` | 運べなかった理由 |

`error.code`: `not_identified` / `token_rejected` / `token_expired` / `not_declared` / `no_provider` / `ambiguous_provider` / `provider_offline` / `person_token_required` / `person_token_rejected` / `origin_required` / `origin_rejected` / `result_rejected` / `too_large` / `rate_limited` / `unknown_outcome`。

- `ask` の `body` は保存しない。残すのは台帳の 1 行 (§6.5)。答える側が繋がっていなければ、Cc が Excubitor に起こさせてから届ける (§6.9)。起こせなければ `provider_offline`。期限 (既定 10 秒、上限 60 秒) までに答えが無ければ `unknown_outcome` を返し、Cc は再送しない。
- `mode: job` の主題は、同じ期限までに `accepted` を答える。終わりは型の `timeoutSeconds` まで待ち、届かなければ台帳を `unknown` にする。
- `result` は Cc が保存してから `ack` する。同じ `id` は 1 回だけ受ける。
- `tell` は Cc が保存してから送り手へ `ack` する。聞く側が切れていれば、繋ぎ直したときに届ける (保持 24 時間)。同じ `from`・`subject`・`key` は 1 回だけ届ける。`tell` に人のトークンは載せない。
- `identify` が通るまでは他のフレームを受けない。5 秒で切る。

## 8. 消える秘密と残る確認

- サービスが相手の身元を証明するためだけに使っていた共有秘密 (`CONFLUX_HOOK_TOKEN`、`GLAB_AEDILIS_CONTEXT_SECRET` の HMAC など) は、`from` で置き換えて消す。
- 「どの利用者の操作か」は本人の委譲が証明する。中継の `from` は「どのサービスが運んできたか」までを示す。
- GLab-Hub が Aedilis へ渡していた所属の宣言 (グループ) は `body` に入れる。Aedilis は `from` が GLab-Hub であることと本人の委譲で受ける。

## 9. 不変条件

| ID | 内容 |
|---|---|
| CC-RELAY-INV-01 | Cernere の鍵で確かめたトークンを持つ接続だけを運ぶ。サービスが名乗った名前を検証なしに使うのは §4.3 の場合だけ |
| CC-RELAY-INV-02 | Cernere の設定があるのに鍵を取れない・検証できないときは接続を断る。トークンなしの形へ自動で落とさない |
| CC-RELAY-INV-03 | トークンなしの形は、ソロで Cernere の設定が無く、接続が loopback のときだけ。その状態を表示する |
| CC-RELAY-INV-04 | 送り手と受け手の両方が宣言した主題だけを運ぶ |
| CC-RELAY-INV-05 | `actor: person` の主題は、Cc が確かめた本人の委譲なしに運ばない。受け側の確認を省かない |
| CC-RELAY-INV-06 | Cc は `body` を読まず、変えず、ログ・監査・LLM への入力に入れない。状態とフローは、`from`・主題・`entity`・由来と、リザルトの `body` 以外の項目だけで追う。トークンと委譲を保存しない。監査に残すのは `from`・届け先・主題・実行者の種別と ID・大きさ・結果・時刻 |
| CC-RELAY-INV-07 | 結果が分からない `ask` を成功にしない。Cc は `ask` を再送しない |
| CC-RELAY-INV-08 | `tell` は保存してから受領を返し、同じ `key` を 2 回届けない |
| CC-RELAY-INV-09 | 旧経路とその秘密は、新経路で同じ連携が通ったことを確かめた組から消す。並行の間の二重の配送は `key` で除く |
| CC-RELAY-INV-10 | 状態の正本はサービス。Cc は写しを持つだけで、サービスの状態を書き換えず、代わりに遷移させない |
| CC-RELAY-INV-11 | 写しを作り直せていないサービス (切断中・`state` 未着・食い違いのまま) の状態は `unknown` と出し、前の値を今の状態として出さない |
| CC-RELAY-INV-12 | フローの FSM が出すのは宣言された `ask` だけ。`actor: person` の動作を Cc のトークンで出さない |
| CC-RELAY-INV-13 | 結果が分からない `ask` でフローを次の状態へ進めない |
| CC-RELAY-INV-14 | フローの個体を作るのは Cc だけ。サービスは個体の ID を振らず、サービスが書いた個体・状態を Cc は使わない |
| CC-RELAY-INV-15 | サービスから届く `ask`・`tell`・`result` は由来を持つ。`by: kick` は台帳で確かめ、合わないものを運ばず、フローを進めない |
| CC-RELAY-INV-16 | リザルトでフローを進めるのは、台帳にあるキックの、届け先が出した (Excubitor 経由では Cc が Excubitor の報告から受けた)、今の試行の、最初の終わりだけ |
| CC-RELAY-INV-17 | 出し直すのは、受け側が `failed` と `retryable: true` を返し、フローに `retry` があるときだけ。同じ冪等キーで出す |
| CC-RELAY-INV-18 | Cc のコードにサービスごとの状態・主題・分岐を書かない。状態と会話の型は各サービスの宣言から読む。宣言との突き合わせを通らないフローの個体は始めない |
| CC-RELAY-INV-19 | 個体・キックの台帳・リザルトは、Horreum を経由して保存してから次へ進める |
| CC-RELAY-INV-20 | 由来・`args`・`refs`・`error.message`・`CONCORDIA_ORIGIN` に、トークン・秘密・個人の情報を入れない |
| CC-RELAY-INV-21 | Excubitor は Cc の指示どおりに起こすだけ。由来とリザルトを判断せず、書き換えない。起動の指示と報告は、Cc との信頼された接続 (loopback) だけで受け渡す |
| CC-RELAY-INV-22 | `blocked` の個体を Cc は自分で進めない。進めるのは人が管制で選んだときだけ |

## 10. 中継の対象にしないもの

- 人のログイン (Cernere の企業セッション、Cloudflare Access)。
- Cernere の資格を持たない送り手: GitHub の webhook、LINE、Discord、Muse、Unity (GLab-UnityHub の本人トークン)。今の受け口と鍵のまま。
- Excubitor の拠点メッシュの token、Vault の配布、DB・KVS の接続情報。
- Excubitor と Cc の間 (起動の指示とその報告、デプロイの通知)。同じ PC の loopback の信頼で繋ぐ (D16)。
- Cc のセッションと Lictor の間 (loopback の内部 API)。

## 11. 移す順と消す秘密

| 段 | 連携 | 主題の例 | 消す秘密・旧経路 |
|---|---|---|---|
| 0 | 土台 | — | — |
| 1 | Cc ⇄ Conflux | `tide.closed`、`build.finished`、`merge.observed`、`identity.role` | `CONFLUX_HOOK_TOKEN`、Conflux の `/api/hooks/*` の Bearer |
| 2 | Cc ⇄ Actio | `sprint.task.create`、`sprint.list`、`chat.message.deliver` | `actioChatSharedSecret`、`tokenEnv` のサービストークン |
| 3 | Gen5 の残り (Ingenium・Voluptas・Discutere・Revisor・Anatomia・Augur)、Excubitor 経由のキック (§6.9) | `playtest.review.posted`、`discussion.concluded` | `VOLUPTAS_AI_PLAYTEST_TOKEN`、`DISCUTERE_PERSONA_BRIDGE_TOKEN` と鍵の対、プレイテスト受け口の鍵 (Cernere の資格を持つ送り手の分)、Excubitor の通知の鍵 (loopback の信頼で足りる)、Revisor の workflow token |
| 4 | GLab-Hub ⇄ Aedilis (AWS → 本社) | `facility.booking.create` (`actor: person`) | `GLAB_AEDILIS_CONTEXT_SECRET` |
| 5 | 状態機械とフロー: 各サービスの `machines` の宣言、Gen5 のフローの書き直し、Hub の状態 | `service.status` | [Hub の状態の口](./hub-status.md) の `x-hub-token` (未実装のまま置き換える) |
| 6 | 運営エンジン (§6.3〜§6.8): 宣言からのスキル一覧、フローの宣言と検査、個体の保存、リザルトでの遷移、Gen5 の送り手の置き換え、Ludellus のフロー | — | Gen5 の送り手の手書きの進行 |

段 0 の中身:

- Cernere: `concordia` を managed project として登録する。中継に繋ぐ各サービスの `service_scopes` に `concordia-relay:connect` を足す (管理者の設定。秘密ではない)。
- Excubitor: catalog に `relay` を足して集積する。Cc・Conflux・Actio・Revisor・Ingenium・Anatomia・Augur の catalog に `cernere_launch_credentials` を足す。
- Cc: 中継口、トークンの検証、宣言の読み取り、届け先の決定、`tell` の保存、監査、`/v1/relay/status`、状態の写しと `/v1/relay/state` (§6)、キックの台帳と由来の確かめ (§6.5)、リザルトの形 (§6.7)。
- 共通: サービス側の接続部品 (トークンの取得と更新、繋ぎ直し、`ask` / `tell` / `result`、由来を付ける、`declRev` を出す)。

段 3 の Excubitor の分: Cc からの起動の指示に由来と `args` を受けて環境変数で渡す、プロセスの終了と結果ファイルを Cc へ返す。Cc の分: 止まっているサービスを起こしてから届ける。

段 6 の保存は Horreum を経由する (D18)。Horreum の、サービスからの読み書きの口が先に要る。

段 4 は、Cc の拠点間リスナー (tailnet 側) で `/relay/ws` を受けることが前提。GLab-Hub の予約連携は本社の Cc が止まると止まる (D5 で受け入れた)。

## 12. 受入条件

| # | 条件 |
|---|---|
| 1 | トークンが無い・署名が合わない・期限切れ・`aud` が Cc でない・`concordia-relay:connect` が無い接続は、`ask` / `tell` を 1 つも運ばれずに切られる |
| 2 | 期限までに `renew` しなかった接続は切られる |
| 3 | Cernere の設定がある状態で Cernere の鍵を取れないとき、接続は断られる (トークンなしの形にならない) |
| 4 | ソロで Cernere の設定が無いとき、loopback の接続はトークンなしで通り、loopback 以外は断られ、`/v1/relay/status` にその状態が出る |
| 5 | 宣言に無い主題の `ask` / `tell` は `not_declared` で返り、相手に届かない |
| 6 | 同じ主題を 2 つのサービスが `answers` に書くと、その主題はどちらへも運ばれない |
| 7 | 答える側が切れている `ask` は `provider_offline`、期限切れは `unknown_outcome` で返り、Cc から再送されない |
| 8 | 聞く側が切れている間の `tell` が、繋ぎ直したあとに 1 回だけ届く |
| 9 | `actor: person` の主題は、本人の委譲が無いと `person_token_required`、署名・期限・`aud` が合わないと `person_token_rejected` で返る |
| 10 | 監査とログに `body`・トークン・委譲が出ない |
| 11 | サービスが繋いで `state` を送ると、`/v1/relay/state` にその個体と状態が出る。知らせが届くたびに宣言どおりに進む |
| 12 | 写しの状態から進めない遷移の知らせは、届け先へ運ばれ、食い違いとして記録され、送り手に `resync` が飛ぶ |
| 13 | 切断中のサービスの状態は `unknown` と出る |
| 14 | Gen5 のフローの現在のステップが、今の `GET /v1/gen5/status` と同じ判定になる |
| 15 | フローが `actor: person` の状態に入ると、Cc は `ask` を出さずに管制カードを出し、人の操作のあとに進む |
| 16 | 動作の `ask` が `unknown_outcome` で返ると、フローは次の状態へ進まない |
| 17 | Cc のセッションが、宣言から作ったスキル一覧だけを見て、URL・トークンなしにサービスへ `ask` を出せる |
| 18 | 段 1 のあと、Cc と Conflux の Vault の紐付けに `CONFLUX_HOOK_TOKEN` が無い状態で Gen5 のステップ 5 が進む |
| 19 | 段 4 のあと、GLab-Hub と Aedilis の Vault の紐付けに `GLAB_AEDILIS_CONTEXT_SECRET` が無い状態で予約が通る |
| 20 | 個体ができるのは、`start.on` の知らせ・人の操作・予定のどれかを Cc が受けたときだけ。同じ `entity` で進行中の個体があれば 2 つ目はできない |
| 21 | 由来の無い `ask`・`tell`・`result` は `origin_required` で返る。自分に届いていないキックを `by: kick` で名乗ると `origin_rejected` で返る |
| 22 | `GET /v1/relay/kicks/:kick` で、根の由来・親子・結果を辿れる |
| 23 | リザルトの結論 (`outcome`) で、フローが定義どおりの行き先へ進む。`refs` の値が次の `ask` の `args` に入る |
| 24 | 型に無い結論、`gives` に無い `refs`、`machines` に無い状態を持つリザルトで、個体は `blocked` になり進まない |
| 25 | 同じキックに終わりが 2 つ届いても、進むのは 1 回。古い `attempt` のリザルトでは進まない |
| 26 | `failed` + `retryable: true` のとき、`retry` の回数まで、同じ冪等キーと増えた `attempt` で出し直される。`retryable: false` と、結果が分からないキックは出し直されない |
| 27 | Cc を再起動しても、個体は保存した状態から続き、終わっていないキックのリザルトを受け取れる |
| 28 | `via: launch` の主題で起動されたプロセスの環境変数に `CONCORDIA_ORIGIN` があり、トークンが入っていない |
| 29 | 結果ファイルを書いたアプリのリザルトが Excubitor 経由で届き、フローが進む。書かずに終わったアプリは、終了コードだけのリザルトになる |
| 30 | `report: self` のサービスが中継に繋いで出したリザルトで、フローが進む |
| 31 | 宣言との突き合わせを通らないフローの定義では個体を始められず、理由が出る |
| 32 | `declRev` が Cc の持つ版と違うサービスが、`/v1/relay/status` に食い違いとして出る |
| 33 | 監査とログに、リザルトの `body` が出ない |
| 34 | 止まっている常駐サービスへの `ask` で、Cc が Excubitor に起こさせ、繋がってから届く。上限までに繋がらなければ `provider_offline` で返る |
| 35 | Excubitor は、Cernere のトークンなしで Cc の起動の指示を受ける。由来の付いた起動の指示は、loopback の口でだけ受ける |
| 36 | `blocked` の個体は、人が管制で選ぶまで進まない。選んだあとは、選んだとおりに進む |
| 37 | 個体・キックの台帳・リザルトの読み書きが Horreum を通り、Cc から PostgreSQL と KVS への直の接続を使わない |

## 13. 未決・未確認

- `service_scopes` は Cernere の管理者の設定で、サービスごとに 1 回入れる必要がある。migration で入れるか、管理画面で入れるか。
- 本人の委譲の今の形 (Corpus の `cernere-service-delegation` は操作ごとの一度限り) を、Cc が確かめたあと受け側がもう一度使えるか。使えなければ Cc は署名と期限と `aud` だけを読み、消費はしない形にする (未確認)。
- `tell` の保持 24 時間の妥当性。
- AWS から本社への往復の遅さが GLab-Hub の予約の操作で許せるか (実測していない)。
- Orbis・Ludellus・Synergos の連携用トークンを同じ形で移すか (今回の優先の外)。
- Ludellus で運営エンジンに回させるフローの中身 (何を主題にし、どこで人が判断するか)。
- 構え (ソロ / 少人数 / 組織) の区切りと、構えごとの既定値。
- フローの宣言をどこに置くか (所有するドメインのリポか、Cc の設定か)。動いている個体は始めたときの版で回す (§6.4) が、版を上げる手順は未定。
- フローの FSM を Cc 本体で動かすか、別プロセスにするか。本体の停止・遅延がそのままフローの停止になる。
- 写しと食い違う遷移を「運んで記録する」のか「運ばず断る」のか。今の案は前者 (状態の正本はサービス)。
- 状態機械の個体が多いサービス (Actio のタスクなど) で、`state` の一覧をどこまで送るか (進行中だけ、など)。
- 運用モード (ソロ / 組織) の判定を、Gen5 の `CONCORDIA_GEN5_MODE` と同じ設定で行うか、運用モードの設定 (未実装) を待つか。
- `declRev` が食い違うサービスを使う状態で、フローを待たせるか。今の案は表示だけ。
- 個体・キックの台帳・リザルトの保持の期間と、PostgreSQL と KVS の割り振り (§6.4 の表は案)。
- Horreum の、サービスからの読み書きの口ができる前に運営エンジンを作るときの扱い。
- 起動を待つ上限 (既定 120 秒) の妥当性と、Cc が起こしてよいサービスの範囲 (今の案は、Excubitor が起動を断らないもの全部)。
- `EXCUBITOR_CONCORDIA_DISPATCH_TOKEN` が今設定されているか (未確認)。
- 会話の型が増えたとき、catalog の `relay:` に置き続けるか、各リポの別ファイルに分けるか。
- 運営エンジンとして残っている穴: 人の判断の状態で使う本人のトークンの入手 (Discord の回答には付かない)、エンジンが出せる主題の絞り、並行と合流、時間による遷移。
