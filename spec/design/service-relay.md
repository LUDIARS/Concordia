# サービス中継 (service relay)

サービス間の連携を、組ごとの共有トークンから「Cernere が発行した実行者のトークン」と「Concordia (Cc) の中継」へ置き換える設計。

- 状態: LLM が作成した設計 (draft)。持ち主の決定は §1 の 10 点まで。実装・実機の確認はしていない。
- 対象: LUDIARS のサービス。先に Gen5 のサービスと GLab-Hub を移す。
- 正本の置き場所: この文書。各サービスのリポジトリには写しを置かず、ここへリンクする。
- 関連: [Cc の役割と運用モード](../plan/2026-12-14-operating-modes.md) 第 0 章 (Cc はサービスの Hub)、[Hub の状態の口](./hub-status.md)、Corpus `spec/plan/auth-plane-consolidation.md` (固定トークンを Cernere の service token へ移す計画 P2〜P5)、Cernere `spec/feature/service-token.md`。

## 1. 持ち主の決定 (2026-12-22)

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
| Excubitor | 起動時に Cernere の project 資格を発行して渡す。各サービスの宣言の集積 (catalog) | 身元を自分で証明しない。データを運ばない |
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

Cc は運ぶだけでなく、繋がる全サービスが今どの状態にあり、次にどこへ進めるかを知っている。知る材料は宣言と、運んだ知らせの主題だけで、`body` は読まない。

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
    on: { sprint.task.created: sprint-running }
  - id: human-adoption
    enter: { ask: tide.adopt, actor: person }  # 人のトークンが要る → 人の判断待ち
```

- 状態に入ったときの動作は `ask` を 1 つ出すことだけ。分岐は届いた知らせの主題で決める。スクリプト・条件式・ループは持たない。
- `actor: person` の動作は、Cc が自分では出せない。その状態でフローを止め、管制カードを出して人の操作を待つ。人のトークンが要るステップが、そのまま「人の判断待ち」になる。
- Cc が出すのは `ask` まで。サービスの状態を進めるのはサービス自身で、Cc は返ってきた知らせで写しとフローを進める (CC-RELAY-INV-10 のまま)。
- 結果が分からない `ask` (`unknown_outcome`) で次の状態へ進めない。フローをその状態に留め、サービスの `state` を読み直す。
- 今の Gen5 の送り手 (`src/gen5-flow/application/driver.ts`) は、この FSM を手で書いたものに当たる。宣言へ書き直し、同じ判定になることを確かめてから置き換える。

**組織の大きさに合わせて回す (D10)。** フローの定義は 1 つで、回し方だけを運用の構えで変える。

- 人の判断の状態は、人の名前ではなく役 (`role`) を書く。例: `enter: { ask: tide.adopt, actor: person, role: 採否を決める人 }`。
- 役を誰が受けるかは Cc の社員名簿で決める。ソロでは全部の役が持ち主 1 人になり、組織では役ごとの担当へ管制カードが行く。
- 同時に回すフローの数と、同じ人が続けて受けてよい役 (実装した人が審査もしてよいか、など) は、構え (ソロ / 少人数 / 組織) ごとの設定にする。フローの定義には書かない。
- 最初に回すフロー: Gen5 のワークフロー (今の 8 ステップ) と、Ludellus の運用。Ludellus のフローの中身は未定義で、この文書では決めない。

## 7. フレーム

1 フレーム 1 つの JSON。上限 256 KiB。

| 向き | `type` | 主な項目 | 意味 |
|---|---|---|---|
| Cc → サービス | `hello` | `v` | 接続の直後 |
| サービス → Cc | `identify` | `token` (ソロで Cernere が無いときは `code`) | サービスのトークン (§4.1) |
| Cc → サービス | `ready` | `code`, `token`, `answers`, `asks`, `tells`, `hears` | Cc のトークンと、Cc が受け付けた宣言 |
| サービス → Cc | `renew` | `token` | 期限の前の差し替え |
| サービス → Cc | `ask` | `id`, `subject`, `body`, `onBehalfOf?`, `deadlineMs?` | 尋ねる |
| Cc → サービス | `ask` | 上と同じ + `from` | 答える側へ届ける |
| サービス → Cc → サービス | `answer` | `id`, `ok`, `body` または `error` | 答え |
| サービス → Cc | `state` | `machines: [{ of, entities: [{ entity, state }] }]` | 今ある個体と状態の一覧 (§6.1)。繋いだ直後と、Cc に求められたとき |
| サービス → Cc | `tell` | `id`, `subject`, `key`, `entity?`, `body` | 知らせる。`key` は重複を除くための値。`entity` は状態機械の個体 |
| Cc → サービス | `tell` | 上と同じ + `from` | 聞く側へ届ける |
| 双方 | `ack` | `id` | `tell` を受け取った |
| Cc → サービス | `resync` | `of?` | `state` の送り直しを求める |
| Cc → サービス | `error` | `id?`, `code`, `message` | 運べなかった理由 |

`error.code`: `not_identified` / `token_rejected` / `token_expired` / `not_declared` / `no_provider` / `ambiguous_provider` / `provider_offline` / `person_token_required` / `person_token_rejected` / `too_large` / `rate_limited` / `unknown_outcome`。

- `ask` は保存しない。答える側が繋がっていなければすぐ `provider_offline`。期限 (既定 10 秒、上限 60 秒) までに答えが無ければ `unknown_outcome` を返し、Cc は再送しない。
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
| CC-RELAY-INV-06 | Cc は `body` を読まず、変えず、ログ・監査・LLM への入力に入れない。状態とフローは `from`・主題・`entity` だけで追う。トークンと委譲を保存しない。監査に残すのは `from`・届け先・主題・実行者の種別と ID・大きさ・結果・時刻 |
| CC-RELAY-INV-07 | 結果が分からない `ask` を成功にしない。Cc は `ask` を再送しない |
| CC-RELAY-INV-08 | `tell` は保存してから受領を返し、同じ `key` を 2 回届けない |
| CC-RELAY-INV-09 | 旧経路とその秘密は、新経路で同じ連携が通ったことを確かめた組から消す。並行の間の二重の配送は `key` で除く |
| CC-RELAY-INV-10 | 状態の正本はサービス。Cc は写しを持つだけで、サービスの状態を書き換えず、代わりに遷移させない |
| CC-RELAY-INV-11 | 写しを作り直せていないサービス (切断中・`state` 未着・食い違いのまま) の状態は `unknown` と出し、前の値を今の状態として出さない |
| CC-RELAY-INV-12 | フローの FSM が出すのは宣言された `ask` だけ。`actor: person` の動作を Cc のトークンで出さない |
| CC-RELAY-INV-13 | 結果が分からない `ask` でフローを次の状態へ進めない |

## 10. 中継の対象にしないもの

- 人のログイン (Cernere の企業セッション、Cloudflare Access)。
- Cernere の資格を持たない送り手: GitHub の webhook、LINE、Discord、Muse、Unity (GLab-UnityHub の本人トークン)。今の受け口と鍵のまま。
- Excubitor の拠点メッシュの token、Vault の配布、DB・KVS の接続情報。
- Cc のセッションと Lictor の間 (loopback の内部 API)。

## 11. 移す順と消す秘密

| 段 | 連携 | 主題の例 | 消す秘密・旧経路 |
|---|---|---|---|
| 0 | 土台 | — | — |
| 1 | Cc ⇄ Conflux | `tide.closed`、`build.finished`、`merge.observed`、`identity.role` | `CONFLUX_HOOK_TOKEN`、Conflux の `/api/hooks/*` の Bearer |
| 2 | Cc ⇄ Actio | `sprint.task.create`、`sprint.list`、`chat.message.deliver` | `actioChatSharedSecret`、`tokenEnv` のサービストークン |
| 3 | Gen5 の残り (Ingenium・Voluptas・Discutere・Revisor・Anatomia・Augur) と Excubitor → Cc の通知 | `playtest.review.posted`、`discussion.concluded`、`service.deployed` | `VOLUPTAS_AI_PLAYTEST_TOKEN`、`DISCUTERE_PERSONA_BRIDGE_TOKEN` と鍵の対、プレイテスト受け口の鍵 (Cernere の資格を持つ送り手の分)、Excubitor の通知の鍵、Revisor の workflow token |
| 4 | GLab-Hub ⇄ Aedilis (AWS → 本社) | `facility.booking.create` (`actor: person`) | `GLAB_AEDILIS_CONTEXT_SECRET` |
| 5 | 状態機械とフロー: 各サービスの `machines` の宣言、Gen5 のフローの書き直し、Hub の状態 | `service.status` | [Hub の状態の口](./hub-status.md) の `x-hub-token` (未実装のまま置き換える) |
| 6 | 運営エンジン (§6.3): 宣言からのスキル一覧、フローの宣言と運用、Gen5 の送り手の置き換え、Ludellus のフロー | — | Gen5 の送り手の手書きの進行 |

段 0 の中身:

- Cernere: `concordia` を managed project として登録する。中継に繋ぐ各サービスの `service_scopes` に `concordia-relay:connect` を足す (管理者の設定。秘密ではない)。
- Excubitor: catalog に `relay` を足して集積する。Cc・Conflux・Actio・Revisor・Ingenium・Anatomia・Augur の catalog に `cernere_launch_credentials` を足す。
- Cc: 中継口、トークンの検証、宣言の読み取り、届け先の決定、`tell` の保存、監査、`/v1/relay/status`、状態の写しと `/v1/relay/state` (§6)。
- 共通: サービス側の接続部品 (トークンの取得と更新、繋ぎ直し、`ask` / `tell`)。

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

## 13. 未決・未確認

- `service_scopes` は Cernere の管理者の設定で、サービスごとに 1 回入れる必要がある。migration で入れるか、管理画面で入れるか。
- 本人の委譲の今の形 (Corpus の `cernere-service-delegation` は操作ごとの一度限り) を、Cc が確かめたあと受け側がもう一度使えるか。使えなければ Cc は署名と期限と `aud` だけを読み、消費はしない形にする (未確認)。
- `tell` の保存先 (Cc の DB か KVS か) と、保持 24 時間の妥当性。
- AWS から本社への往復の遅さが GLab-Hub の予約の操作で許せるか (実測していない)。
- Orbis・Ludellus・Synergos の連携用トークンを同じ形で移すか (今回の優先の外)。
- Ludellus で運営エンジンに回させるフローの中身 (何を主題にし、どこで人が判断するか)。
- 構え (ソロ / 少人数 / 組織) の区切りと、構えごとの既定値。
- フローの宣言をどこに置くか (所有するドメインのリポか、Cc の設定か) と、動かしたまま定義を変えたときの扱い。
- フローの FSM を Cc 本体で動かすか、別プロセスにするか。本体の停止・遅延がそのままフローの停止になる。
- 写しと食い違う遷移を「運んで記録する」のか「運ばず断る」のか。今の案は前者 (状態の正本はサービス)。
- 状態機械の個体が多いサービス (Actio のタスクなど) で、`state` の一覧をどこまで送るか (進行中だけ、など)。
- 運用モード (ソロ / 組織) の判定を、Gen5 の `CONCORDIA_GEN5_MODE` と同じ設定で行うか、運用モードの設定 (未実装) を待つか。
