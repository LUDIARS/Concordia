# Concordia 運営エンジンの機能カタログと共通通信契約

**設計提案・レビュー用**　対象はサービスの提供者、Concordia（Cc）のフロー設計者、運用・認可担当者。採番、実装、移行、実機検証は行っていない。§1 が照合結果、§2 以降が提案。§8.5 は追加のユーザー決定と具体化案を含む。ただし「追加決定」に対応する発言と決定番号の記録は、本書にも中継案 §1 にも無い。D1〜D19 と同列の決定としては扱わず、本人の追認待ちとする (§10.2 の U4)。既定を引用する箇所は出所を示す。資料の版と検証範囲は末尾にまとめた。

**設計の中心**　各サービスが「何を頼めるか、どの状態で何が起こるか、結果をどう確かめるか」を一つの宣言で公開する。Cc は宣言と許可を照合し、フロー開始時に版を固定する。実行中に追加された機能や緩められた条件は、その run に流入しない。機能を追加する通常の作業は、提供側での宣言・実装・適合試験、運用側での許可、フロー定義の更新で完結する。

**具体例**　既存ビルドの対象版と成果物参照を Conflux に登録し、同じ対象版を読み返す。受付、登録の成功、試遊可能になったこと、タスクの完了条件を満たしたことを別々に判定する。この例はビルドや配布を起動しない。

**読み方**　差分は §1・§10、機能宣言は §3・§4、通信は §5〜§7、具体例とトレースは §8・§9、受入判定は §11。Cloud 実装ワークの完了条件は §8.5 にまとめた。

**変更記録**

- 2026-12-23 レビュー反映。追加・変更した契約はすべて提案 (LLM 作成の draft、本人未承認) で、実装も試験もしていない。[サービス中継の改訂案](service-relay.md) と同じ名前「提案 C1〜C10」で揃えた。
- §2.1: 開始キーに project を入れて中継案と揃えた。並列 (C9) と tenant (C10) が未定義であることを書いた。
- §5.2、§5.2.1 (新設): 承認の束縛項目の並びを中継案と揃え、承認消費の束 (C1)、decision 記録 (C2)、選択肢の分類 (C3)、通知経由の回答 (C6) を足した。
- §6.2、§7.1〜7.3、§8.1: 未受付確定の kick と再発行 (C5)、Cancel の expectedSeq と throughSeq (C7)、復旧時の本人再認証 (C4) を足した。§7.3.1〜7.3.2 は中継案 §6.10〜6.11 を正本とする写しとした。
- §8.5.1〜8.5.4: 既存のマージ認可・自動提出との不整合を未決として書き、出版の再照合・語彙・absent・空差分・時刻の注記 (C8、§8.5.4 新設) を足した。
- §10.1、§10.2、§11: 判断待ち U1〜U18 (選択肢の正本は中継案 §13.1) と、対応するチェック項目を足した。

## 1. 現物との照合

|対象|確認した契約・コード|この設計への影響|
|---|---|---|
|AIFormat|`protocol/README.md`、`service-transport.md` は planned。`common-identifiers.md` は採用確認値。`FORMAT_SPEC.md` は状態、拒否、競合、再実行、復旧を操作ごとに要求|プロトコルの実装済みとはみなさない。下記の 6 操作に番号はない|
|Cc|`spec/design/service-relay.md` の初回確認版は D1〜D15。後続の添付版で D16〜D19（Ex の役割、Cc による起動、Ho 経由の保存、人の判断）も確認。主題、由来、サービスが持つ型、Cc の run と kick、Ex 経由の起動と結果を扱う。`hub-status.md` も draft|主題で選び、Cc が開始し、由来を記録する。サービスの業務状態、集約した `service.status`、プロセス死活、個々の依頼の GetStatus を区別する|
|Cc の既存処理|Gen5 の `steps.ts` は 8 工程と `source:kind`、`driver.ts` は提案や採否などの個別処理を持つ。task-workflow v3 は task 本文・状態・`pluginPayload.runs[]` を Actio、delegation run を Cc に置く|新しい共通エンジンに既存の個別分岐を移植しない。既存 task・委託 run と新しい workflow run は別 ID|
|Actio|`GET /api/tasks` の要約は通常 `description / requirements / completionEvidence / publicSummary` を除外。詳細は `GET /api/tasks/:id`。Cc 側は本人、project、team、source などの binding を確認|一覧から完了条件を推測しない。既存の task 更新や run 履歴への追記を新 FSM のコミットに使わない|
|Nexus（Nx）|セッション起動・担当選択と Cc 側の割当・実行記録の対応は、権限のある環境で両端を確認する|貸出失効だけで業務取消完了と扱わない|
|Lictor（Li）|`POST /v1/sessions`、`/ws?session=…`、セッション event、`/v1/taskflow/tasks` 中継、確認済みの親子関係に沿う質問・回答。Cc 連携は best-effort|セッション断は観測の途絶。会話の転送や回答文字列に承認権限は生じない|
|Excubitor（Ex）|所有リポ直下の `excubitor.catalog.yaml` の `services[]` が起動・監視の正本。信頼した定義元のみ、コード衝突は除外、一時的読取不良で前回正常値を保持し得る。確認した `ServiceSchema` に relay 宣言を確認できない|起動対象と機能公開を分離。Ex のキャッシュ、プロセス起動、health 成功のいずれも機能実行を許可しない|
|Conflux（Cf）|`POST /api/hooks/build-events` を受け、対象一致、正整数 seq、古い通知と終端後の更新を抑止。成果物は成功時だけ。試遊完了には対象版の成功と成果物が必要。`/v1/management/events` は `event_key` と outbox。Cc 側ビルド配線は Cf 仕様で未定義・未配備|この文書の読み取り・登録は追加案。既存の HTTP hook を新しい共通操作と同一視しない。Cf は参照を所有し、本体は外部保管|
|Cernere（Cr）|service token は PASETO v4.public、署名対象 `kind=service`、登録由来の sub・aud・scope。共通 transport の資格選択と利用者証明の失効照会形式は未確定|Cr は認証・委譲・失効確認を担う。業務本文の中継は Cc に限る|

未 push の別設計は取得できず未確認。公開済み main の草案と混ぜない。現物確認はソースと仕様の静的照合であり、稼働環境や互換性の証明にはならない。

## 2. 正本と許可境界

|誰が決めるか|永続化する事実|他者ができること|
|---|---|---|
|Actio|タスクのゴール、前提、完了条件と対象タスクの識別・改訂|Cc が権限内で詳細を読み、条件の版と参照を固定する。新ワークフローに関して Actio の役割はここまで|
|Cc|フロー定義版、run、開始理由、現在ステップ、条件ごとの判定と証跡参照、承認待ち、kick、再試行、停止、最終判定|サービスは事実を報告できる。run の作成・遷移・再開は Cc だけが行う|
|各提供サービス|公開宣言、受付台帳、実行と効果、業務対象の状態、結果、通知待ち|Cc は検証した写しを持つ。サービスは処理直前にも対象の現在状態を再検査する|
|Ex／成果物保管者|Ex はプロセスの死活・起動定義。保管者は成果物本体、世代、閲覧条件|Cc は識別子で参照する。起動権限と本体閲覧権限を個別に判定する|

### 2.1 タスクから run まで

1. Cc は認証済みの人の操作、認可した予定、許可した事実通知のいずれかを起点にする。`(tenant, project, flow, startKey)` を一意に予約する (中継案 §6.4 と揃えた。従来の本書は project を欠いていた)。同じ開始要求は同じ run を返す。`once=entity` なら対象別に進行中の run も一つに絞る。通知から任意のフロー名を受け取らない。
2. `TaskBasis = {tenant,project,taskId,revision,goalRef,preconditions[],criteria[]}` を取得。各条件は `{id,definitionRef}`。各 Ref は版付き、閲覧制御付きの参照。これは論理ビューの提案で、Actio に同名列があるという意味ではない。安定した revision がなければ対象項目の正規化ダイジェストを使う。固定版を後で参照できない場合は保護された条件スナップショットを Cc に保つか開始を止める。曖昧な自由文は人が条件と証跡の対応を確定するまで待つ。
3. フロー所有者の定義は `flow, rev, start, initial, states[], criteriaBindings` を持つ。非終端状態は `id, enter?, result, on, stalledAfterMs, retry?, fallback?`。enter は一つの主題と型付き入力の名前対応だけ。定数は検証済みの ID・列挙値に限る。result は outcome または終端種別から次状態への表、on は発信者と対象を照合した事実からの表。終端は `completed / failed / cancelled / timed_out`。条件には結論・証跡参照・人の判定のいずれを要求するかを定義する。任意式、スクリプト、動的な宛先、無制限ループは許さない。人の判断を待つ状態は、拒否と期限切れの遷移先を必ず持つ (提案 C2・C3、§5.2.1。キー名は G0 で決める)。
4. Cc は事前条件を検査し、全ステップを固定して開始。副作用前と完了判定前にタスク改訂を再確認する。取得不能・改訂差は blocked とし、既発生の効果を照合してから人が旧 run 継続可否か新 run を判断する。最終判定は読取時点の版を明記し、Actio と Cc の分散トランザクションを仮定しない。すべての必須条件に対象版の証跡がそろったときだけ completed。新経路から Actio に run 状態を書き戻さない。

**未定義の範囲 (2026-12-23 レビュー反映)**

- **並列（提案 C9）**　本契約は、状態ごとに一つの enter と、run ごとに一つの activeKick を前提にしている。複数の進行中 kick、合流条件、片方が失敗したときの終端、取消対象の一覧は定義していない。推奨案は、P0 を逐次だけにし、並列と合流をこれらの契約が決まるまで P0 の合格条件と QA ケースから外すこと。決めるのは本人 (§10.2 の U7)。
- **tenant（提案 C10）**　tenant は Context、一意キー、承認の束縛に入るが、正本と取得元を定めていない。§3.1 の「認証済みの操作境界から取得」は、取得元の資格に該当する項目が決まっておらず、そのままでは実行できない。Cc の基準版 82e293a1 のコードと仕様に tenant という語は無い (§10.2 の U8)。

### 2.2 できることの上限

**実効許可は共通部分**。提供側の宣言、依頼側の許可主題、固定済みフロー、運用者が登録した機能と対象範囲、現在のサービス権限、必要な本人権限、提供側のローカル制約のすべてを満たす。承認が必要なら、これに独立した人の許可を加える。どれかが不明なら実行しない。説明文、AI の提案、カタログの変更、既知の ID は許可にならない。

- 提供側は実装済みの有限個のハンドラにだけ対応させる。Cc は主題解決、型検査、固定表での遷移だけを行う。任意の遠隔コマンド、自由形式の実行指示、任意 URL・ファイル、ネットワーク探索、秘密情報の取得、実行コードの取得を表現する型を持たせない。
- 新しいサービス固有の照合や既存 API との変換はそのサービスの責任。Cc のコード変更が必要なのは、全体で合意する型・通信契約・認可方式の追加時。対応していない機能は非公開のままにする。

## 3. 機能カタログのデータ契約

### 3.1 公開単位と文法

各サービスのリリースに宣言を同梱し、同じ内容を Describe で公開する。リポ内の配置候補は `spec/interface/capabilities.json`。Ex の起動 YAML に同じ型を重ねて書かない。JSON は編集・例示用。送受信には §5 の CBOR を使う。

以下は初版の提案。`?` はキー省略可、それ以外は必須。`T[]` は空可、`T+` は 1 件以上。map は記載したキーだけを許可。型変換、暗黙の既定値、null、重複キーは禁止。配列は特記なき限り最大 64 件、名前・ID の重複禁止。集合を表す配列はキーの ASCII 昇順、順序に意味がある配列はその順を保持。文字列は値自体、レコードは subject、name、of のうち該当する一意キーで整列する。遷移は (from,on)、touches は (of,state) 順。上位の transport と Lorica の制限が厳しいときはそちらに従う。

|型|範囲・意味|
|---|---|
|Id / Name / Subject|Id は ASCII `[A-Za-z0-9][A-Za-z0-9._-]{0,95}`。Name は `[a-z][a-z0-9-]{0,47}`。Subject は Name をドットで 2〜4 節連結。環境名、URL、サービス接頭辞を使わない|
|Service|該当する `services[].code` の文字列そのもの。信頼済み登録との完全一致。略称・リポ名・Cr の sub から合成しない|
|U / P / Ms / Time|U は整数 0〜9007199254740991、P は正の U。Ms は 1〜86400000 の整数ミリ秒。Time は UTC `YYYY-MM-DDThh:mm:ss.sssZ` の実在時刻。時刻で通知を整列しない|
|Version / Hash / Commit|Version は先頭ゼロなしの `major.minor.patch`、各 0〜65535、major は正。Hash は SHA-256 小文字 hex 64 桁。Commit はリポの方式に一致する小文字 hex 40 または 64 桁、短縮不可|
|Text / bool|Text は制御文字なし UTF-8、1〜512 bytes、表示専用。bool は true / false のみ。説明文は命令として解釈しない|

|map|キーと型|制約|
|---|---|---|
|Catalog|`schema:Version, service:Service, revision:P, summary:Text, answers:Action[], asks:Subject[], tells:Event[], hears:Subject[], machines:Machine[], extensions?:map`|revision は提供者内で単調増加。answers は subject 一意。tells は送信可能、hears は購読候補。利用許可は別途必要|
|Action|`subject:Subject, version:Version, summary:Text, needs:Fields, outcomes:Outcome+, errors:Failure[], events:Subject[], exec:Exec, auth:Auth, lifecycle:Life`|events は tells の部分集合。outcomes・errors は name 一意。共通制御エラーは全操作に適用|
|Fields|`{Name:Field}`、最大 32 件。Field は `{type,required:bool,values?:Name+,of?:Name}`|type は `id / commit / hash / uint / positive / bool / time / enum / entity / artifact`。enum のみ values 必須、entity のみ of 必須。省略可能な値は欠落を保持。余分な引数は禁止|
|Outcome|`name:Name, gives:Fields, touches:Touch[]`|Touch は `{of:Name,state:Name}`。of は machine に存在し、state はその状態集合に含まれる。成功結果は該当 gives と touches を満たす|
|Machine|`of:Name, states:Name+, initial:Name, terminal:Name[], transitions:Transition[]`|Transition は `{from:Name,on:Subject,to:Name}`。on は tells に存在。状態は宣言内、(from,on) は一意、終端からの辺なし。対象の一意キーは tenant・project・service・of・entity|
|Event|`subject:Subject, fields:Fields, of?:Name`|of があれば対象とその業務版を必須とする。状態を変える事実には対応する transition が必要。実行進捗・終端通知は §6 の共通型|
|Failure|`name:Name, retryable:bool, effect:enum, recovery:enum`|effect は `none / committed / partial / unknown`。recovery は `correct / retry / reconcile / manual`。retryable=true は none かつ retry のみ。共通 error.code と別の業務理由|
|Exec|`mode, effect, dedupe, cancel, waitMs:Ms, timeoutMs:Ms, heartbeatMs?:Ms, retainMs:P, maxAttempts:P, via, report`|mode=reply/job、effect=read/write、dedupe=durable、cancel=none/cooperative。waitMs ≤ timeoutMs。job のみ heartbeatMs 必須かつ timeoutMs 未満。maxAttempts は初回込み 1〜8。via=relay/launch、report=self/excubitor。relay は self、launch は job 限定。保持条件は §7|
|Auth|`actor, scopes:Subject+, resource:Name+, approval, role?:Name`|actor=service/person。resource は project と必須入力名から組み立てる対象キーのリスト。approval=none/human、human のみ role 必須。scopes は提案する論理要求名で、実際の Cr grant への未登録対応は拒否|
|Life|`{state, sunset?:Time}`|active は sunset 禁止、deprecated は必須。withdrawn は旧宣言を残した廃止表示。緊急失効は別の拒否台帳でも即時に扱う|

id、commit、hash、uint、positive、bool、time はそれぞれ Id、Commit、Hash、U、P、bool、Time に一致する。enum は values のいずれか一つ。各列挙の値は記載どおりの大小文字・記号を使う。用途外の values、of、heartbeatMs、role を禁止する。Event の of と entity 型の of は同じ宣言内の Machine を引く。extensions は最大 16 項目。

`entity` は `{of:Name,entity:Id,revision:P}`。`artifact` は次の閉じた map。すべて必須。これは閲覧証明を含まない参照である。

```json
{
  "store":"approved-store","object":"obj-28","generation":"rev-9",
  "project":"demo","variant":"v2","build":"b7",
  "commit":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  "sha256":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
  "sizeBytes":4096,"platform":"web","delivery":"download"
}
```

store・platform は許可一覧の Name、object・generation・project・variant・build は Id、commit は Commit、sha256 は Hash、sizeBytes は U かつプロジェクト上限内。delivery は download/deployable のみ。tenant は認証済みの操作境界から取得し、参照先の所有者と照合する。保管者側で世代、対象、サイズ、内容ダイジェスト、現時点の読取権限を検査する。参照を受け取っただけで取得・展開・配布しない。失効や消失は未確認として止め、最新世代で代用しない。

### 3.2 版と番号

- Describe は `{catalog:Catalog,declRev:Hash}` を返す。declRev は Catalog 単体の決定的 CBOR に対するダイジェスト。初版では UTF-8 そのまま、最短の整数と長さ、確定長、map のキーは符号化済みキーのバイト辞書順、配列は規定順とする。再計算して照合する。ダイジェストは差替え検知用。登録した公開元とリリースの照合を別に行う。
- schema は文法、revision と declRev は宣言全体、Action.version は主題の意味、flow.rev はフロー、transport の contractVersion は共通操作の符号化契約を表す。異なる版を相互に代用しない。schema の対応範囲外、未知の型・列挙・必須項目・制約は宣言を隔離。extensions だけは `{Subject:Text}` の非動作注記を許し、未知の注記を実行判断から除外しハッシュには含める。
- patch は表示修正、minor は既存入力・結果・意味を変えない追加（例として任意入力を省略した場合の挙動が不変のとき）。必須化、範囲縮小、新しい結論や状態の出現、認可条件・副作用・取消・再送意味の変更は major。変更後は互換な更新も再検証し、既存 run の pin は動かさない。同じ action 版の異なる意味は拒否する。
- AIFormat 台帳では operation と error.code は各 u16、上位 1 byte が契約、下位 1 byte がその内訳。`0x00 / 0x01 / 0x02` は transport / UX 参照 / UX 価値対話。`0x0101` の operation は `ux.documents.read`。error の `0x0000` は禁止。共通 6 操作と新しい error は**未採番**。以下の操作名・大文字名は台帳登録候補。正式決定まで wire 送信不可。既存番号の流用・空き推定・文字列を数値欄へ代入する実装を禁じる。
- 共通操作の番号を主題ごとに増やさない。機能は `(Service,Subject,Version)`、通知・業務理由はその版の名前で参照する。service、認証タイプ、主題、状態にローカルな数値 ID を割り当てて送らない。複数サービスで数値が必要になれば AIFormat 所有者が意味・型・版・根拠・廃止を登録し、提供側と Cc の両方で衝突検査。廃番は再利用しない。

### 3.3 宣言例

Cf 所有の **追加候補**。既存 build 全体の状態機械と区別するため、対象版にひもづく「登録記録」を一つの対象とする。既存ビルドが requested または running で、信頼済みの成功報告と登録済み保管物がある場合だけ、対象版の成功と参照を同時登録する狭い例。採用するまで両主題とも実行不可。

```json
{
  "schema":"1.0.0","service":"conflux","revision":12,
  "summary":"対象版のビルド結果と試遊成果物を照合する",
  "answers":[
    {
      "subject":"build.record.read","version":"1.0.0","summary":"対象版の記録を読む",
      "needs":{
        "build":{"type":"id","required":true},
        "commit":{"type":"commit","required":true},
        "variant":{"type":"id","required":true}
      },
      "outcomes":[
        {"name":"pending","gives":{"state":{"type":"enum","values":["failed","not-connected","requested","running","succeeded","unknown"],"required":true}},"touches":[]},
        {"name":"ready","gives":{"artifact":{"type":"artifact","required":true},"seq":{"type":"positive","required":true}},"touches":[]}
      ],
      "errors":[{"name":"target-mismatch","retryable":false,"effect":"none","recovery":"correct"}],
      "events":[],
      "exec":{"mode":"reply","effect":"read","dedupe":"durable","cancel":"none","waitMs":800,"timeoutMs":3000,"retainMs":604800000,"maxAttempts":1,"via":"relay","report":"self"},
      "auth":{"actor":"service","scopes":["build.record.read"],"resource":["project","build","commit","variant"],"approval":"none"},
      "lifecycle":{"state":"active"}
    },
    {
      "subject":"build.record.register","version":"1.0.0","summary":"確認済みの成功と成果物参照を登録する",
      "needs":{
        "artifact":{"type":"artifact","required":true},
        "build":{"type":"id","required":true},
        "commit":{"type":"commit","required":true},
        "seq":{"type":"positive","required":true},
        "variant":{"type":"id","required":true}
      },
      "outcomes":[{"name":"recorded","gives":{"artifact":{"type":"artifact","required":true},"seq":{"type":"positive","required":true}},"touches":[{"of":"record","state":"registered"}]}],
      "errors":[
        {"name":"sequence-conflict","retryable":false,"effect":"none","recovery":"reconcile"},
        {"name":"store-busy","retryable":true,"effect":"none","recovery":"retry"},
        {"name":"target-mismatch","retryable":false,"effect":"none","recovery":"correct"}
      ],
      "events":["build.record.registered"],
      "exec":{"mode":"job","effect":"write","dedupe":"durable","cancel":"cooperative","waitMs":1000,"timeoutMs":30000,"heartbeatMs":5000,"retainMs":604800000,"maxAttempts":2,"via":"relay","report":"self"},
      "auth":{"actor":"person","scopes":["build.record.register"],"resource":["project","build","commit","variant"],"approval":"human","role":"reviewer"},
      "lifecycle":{"state":"active"}
    }
  ],
  "asks":[],"hears":[],
  "tells":[{"subject":"build.record.registered","of":"record","fields":{"seq":{"type":"positive","required":true}}}],
  "machines":[{"of":"record","states":["absent","registered"],"initial":"absent","terminal":["registered"],"transitions":[{"from":"absent","on":"build.record.registered","to":"registered"}]}]
}
```

`pending` は「この読み取りで試遊可能を確認できない」の総称。failed は失敗、unknown は照合待ち、succeeded でも成果物なしなら未達。登録の業務 seq は既存の eventSeq より大きいことを要し、同じ値の異なる内容は sequence-conflict とする。一度の登録で複数成果物が候補になる場合は自動で先頭を選ばず、対象を一意にできなければ target-mismatch とする。Cf の `not_connected` はこの例に限り提供側が `not-connected` に変換する。既存 Cf が持つ http(s) URI は提供側内部で承認済みの保管記録と対応させる。対応不能なら拒否し、Cc に任意 URI の解決をさせない。ダイジェストや世代の必須化は現行より強い追加要件。


## 4. 登録、発見、更新と廃止

1. **登録**　運用者が tenant ごとに、信頼する定義元、Service、Cr の主体・宛先との対応、接続相手、許可した接続先、公開リリースの revision・declRev、扱える主題と資源の上限を登録する。Ex のコード一致を確認する。Cc は登録済みの相手だけに接続する。カタログが接続先や別の資格発行先を指定することはできない。
2. **発見**　登録時、起動後、再接続、許可された更新通知、期限前の定期照合で Cc から Describe。通知は再照会のきっかけだけ。未起動時に検証済みの静的宣言を事前検査に用いてよい。実行時は稼働個体の Describe で一致を確認する。発見のための自動起動は行わない。認可済みの依頼で停止を確認した場合は D17 に従い Cc が Ex に起動を指示する。
3. **検証**　認証した提供者、登録済みリリース、Service、版、ハッシュを照合し、文法、最大サイズ、参照の閉包、状態の到達可能性、権限境界、保持期限、operation 対応を検査する。権限外の主題を含む候補は隔離。複数の所有者が同じ Service を宣言した場合はそのコードを除外。ルーティング領域内で同一主題に異なる提供者が答えるなら `ambiguous_provider`、ゼロなら `no_provider`。同一提供者の複製は同じ版・同じ永続台帳を共有する場合だけまとめる。
4. **公開**　候補は `candidate → verified → active → draining → retired`。不正候補は quarantined、緊急失効は revoked。変更履歴と検証理由を保存し、一括で参照先を切り替える。カタログ一覧は呼出者が閲覧できる範囲のみ。Cc の生成した表示用一覧を新しい宣言元にしない。
5. **フロー検査と固定**　開始前に asks と answers、tells と hears、権限要求、出力から入力への型と必須性、全分岐の行き先、終端への到達、待ち上限、承認担当、証跡、再試行上限を照合。前段の任意出力を無条件で後段の必須入力に使えない。`Pin={service,subject,version,revision,declRev,contractVersion}` を各ステップに保存。フロー・タスクの版、定義のコピー、実行許可の判定時のポリシー版も保存する。許可自体は固定しない。
6. **更新**　revision 逆行、同じ revision の別 digest は隔離。更新失敗で旧正常値を表示できても、実機版・有効期限・失効を確認できなければ新規実行不可。旧版併存は同じ提供者が固定版の応答と処理を保証する間だけ。稼働版の不一致は blocked。既存版の読み直しが可能な限り、旧 kick は旧版で照合する。ロールバックも新しい revision として審査する。
7. **廃止**　deprecated では新しい run の採用を止め、既存 pin のみ sunset まで許す。withdrawn・sunset 後は新しい Execute を停止。既存処理の状態照会、結果の読取、取消、通知受領は保持期間中、別途許可して維持する。失効時は即座に対象権限を遮断し、許可された経路で照合する。版移行は未決着の効果を解消し、入力と条件を再検証し、必要な再承認後に後継 run を作り相互参照する。自動で最新版に切り替えない。

Cc は停止を確認した許可済み対象に限り Ex に起動を指示する。元 kick と起動用の子 kick、起動個体と launchId を記録し、同時要求をまとめる。Ex 受付、実起動、health、準備確認、業務結果を区別し、権限と版を再検査してから配送する。Ex は中継に参加せず、報告内容を判断しない。report=self ではアプリ、report=excubitor ではその起動に結び付いたアプリの結果ファイルのみが業務結果の根拠となる。後者は信頼されたローカル経路で Ex が運び、Cc が検証する。終了コードだけでは終端を作らない。非接続アプリは起動前のリリース照合、起動後の照会、重複排除を保証できる場合だけ扱う。

## 5. 伝送と要求単位の検証

### 5.1 AIFormat に従う部分

新しい 6 操作はすべてサービス間 transport で運ぶ。TCP、TLS 1.3 の相互認証、専用 ALPN、0-RTT 無効、途中で TLS を終端しない。固定数値は符号なし big-endian。要求・応答・エラーは**すべて無圧縮**。HTTP、WS、JSON フレームを新契約に混在させない。既存 API の一括切替は行わない。

```text
frame     = length:u32 | kind:u8 | requestId:u32 | body
length    = 5 + bytes(body)
request   = operation:u16 | contractVersion:u16
            | serviceAuthLength:u16 | serviceAuth
            | subjectAuthLength:u16 | subjectAuth | params:CBOR-map
response  = CBOR-map
error     = code:u16 | flags:u8 | messageLength:u16 | message:utf8 | diagnostics:CBOR-array
kind      = 1 request / 2 response / 3 error / 4 ping / 5 pong
```

- ping/pong は空 body。pong は同じ requestId。要求は client → server、応答は逆。Cc が提供者に出す 5 操作と、提供者が Cc に出す ReportEvent は**それぞれ発信側が client となる接続**を使う。逆向きの接続がない間は送信待ちに保ち、Cc が照会する。トンネル内でも同じ規則。
- 要求一件につき同じ requestId の response か error を一度だけ返す。照合キーはローカルの接続世代と未決の requestId。順不同を許す。待ち上限後も未回収 ID を使い回さず、遅延応答を回収するか接続を閉じる。再接続時は新しい世代を発行する。
- length が 5 未満・上限超過、未知 kind は切断。不正な固定部・長さは `TRANSPORT_MALFORMED (0x0001)`、未提供 operation は `TRANSPORT_OPERATION_UNKNOWN (0x0002)`。契約版、資格の順に検査し、資格の検証前に params を解析しない。不正な response/error は client が切断する。
- CBOR は一項目のみで末尾余りなし。確定長、最短整数、text key 一意、整数・文字列・配列・map・真偽値・null のみが transport で許可され、本提案のデータ型は null も使わない。浮動小数、byte string、tag、undefined、上限逸脱などは拒否。CBOR 違反は `TRANSPORT_MALFORMED`。ライブラリで map に変換する前に重複を検知する。
- `flags` の bit 0 のみが retryable。他は送信 0、受信時無視。message は表示専用。資格値、利用者証明、params 本文、生フレームをログ・トレース・LLM 入力に残さない。

### 5.2 認証・認可・人間承認

|判定|実施主体と内容|
|---|---|
|接続と毎要求の認証|両端の接続相手を検証し、受信側が毎回、非空の serviceAuth と必要な subjectAuth を検証。接続相手・登録主体・署名・期限・宛先・発行元・種別の不一致を拒否する。接続開始時の一回で済ませない|
|資格種別|AIFormat の JWT `tokenType=project / tool / user_access` はそれぞれサービスの Cr 接続、ツール自身、Cr 自身の利用者用。PASETO v4.public `kind=service` はサービス間用、`kind=user_for_project` は対象プロジェクト本人用。grant_type や応答の tokenType を署名対象の種別と混同しない。serviceAuth は宛先限定の service 資格を候補とするが正式選定は別決定|
|本人と委譲|人由来の要求には本人の証明を付ける。本人なしの純粋なサービス処理だけ subjectAuthLength=0。actor=person は自動処理不可。Cc 宛ての利用者 token、user_for_project を転送しない。各区間で宛先・操作・対象を限定した別の委譲を取得し、本人の opt-out を再評価する。単回証明を二重消費しない。方式が成立しなければ待機|
|失効確認|Cc と提供者は各自の Cr 常時セッションで利用者証明の失効を照会。切断したら当該サービスと Cr の双方で利用者セッション・関連証明・認可結果を直ちに失効。再接続しても復元しない。再認証が必要。照会不能をサービス単独の要求に変えない|
|資源ごとの認可|本人とサービスの両方について各受信者が現在の scope、tenant、project、対象、主題、操作、データ区分、停止・失効を照合。Describe、状態、結果、取消、通知、成果物の読取に独立の権限。report は登録済みの報告者と kick の組を照合する。Cc が認可しても提供者が再度判断する|
|人間の許可|提供側、フロー、組織方針のどれかが要求すれば待機。承認者本人の認証、対象ロール、職務分離、意思表示、失効、期限を別に検証。本人資格を持つことだけで承認済みにしない。AI の出力、Li の回答、Discord の表示だけでは成立しない|

承認記録は `approvalId, approverRef, decision, policyRev` と、次の束縛項目を持つ。対象 (`tenant, project, run`)、固定版 (`taskRevision, pin`)、`inputHash`、工程 (`stepInstanceId`)、試行 (`attempt`)、効果 (`idem`)、役割 (`role`)、期限 (`expiresAt`)、`kick`。項目と並びは中継案 §4.2 と同じ (提案 C1)。従来の列挙にあった `step` は stepInstanceId (Origin.step と同じ値)、`effect` は論理効果の idem を指すものとして揃えた。decision は allow/deny で、回答の値を表す。§5.2.1 の decision 記録 (判断そのもの) とは別のもの。Cc は提示した内容と決定を監査し、提供者は認可済みの検証経路で同一の許可を独立確認する。確認用 ID は権限を運ばない。提供者は初回受付時に approvalId を一つの kick に限り予約し、同じ kick の照会に再消費しない。この提供者側の「予約」と、Cc 側の「判断の消費」(§5.2.1) は別の出来事で、Cc の消費が先に起こる。効果確定直前にも失効・期限・対象の不変を確認する。変更、別試行、却下、期限切れ、重複消費では実行しない。拒否の遷移先はフロー定義に必須とする (提案 C3。従来は「フローの明示分岐か blocked」)。既発生の効果は失効で巻き戻さない。

#### 5.2.1 判断 (decision) の記録と回答（提案 C1〜C3・C6、LLM 作成の draft、本人未承認）

人の判断を待つ工程ごとに、Cc が decision 記録を一つ持つ。G0 で凍結する型に入れる。型は本節を正本とし、遷移にかかわる規則は中継案 §6.8 にも同じ内容を書いた。

|項目|意味|
|---|---|
|`decisionId, decisionRev`|判断の ID と版。版は拘束項目が変わるたびに進む|
|`work, run, stepInstanceId, stateRevision`|判断が属する work、run、工程の発生、状態の版|
|`role`|回答できる役割|
|`taskRevision, pin, inputHash, policyRev`|判断の対象を固定する版と入力|
|`expiresAt`|期限。Cc が回答を受領した時刻で判定する。押下の時刻や通知の表示時刻は使わない|
|`status`|open (未回答) / consumed (消費) / denied (拒否) / expired (期限切れ) / superseded (置換)。英字の列挙名は候補|
|`approvalId?, kick?`|consumed のときだけ必須。その消費で採番した承認と kick|

- **採番の時点**　idem は工程の発生時 (判断待ちに入る時) に採番し、工程の記録に持つ。kick と approvalId は回答の取引の中で採番する。
- **回答の条件付き更新**　run が waiting_person で、`(decisionId, decisionRev, stepInstanceId, stateRevision)` が現在値と一致し、status が open で、取消意図が無いときだけ確定する。§7.1 の通常進行の組は activeKick を含み、判断待ちの間は使えない。
- **承認消費の束 (C1)**　許可の回答では、decision を consumed にする・approvalId を採番する・kick(prepared) を作る・送信予定を置く、の四つを run の遷移と同じ一つの束 (同一取引) で保存する。片方だけが保存された停止点を作らない。
- **置換**　待機中に拘束項目 (taskRevision、pin、inputHash、役割、policyRev など) のどれかが変わったら、同じ取引で旧版を superseded にし、decisionRev を進めた新版を open で出す。カードは常に一枚。
- **通知経由の回答 (C6)**　判断を消費できるのは、Cc 宛ての本人認証が成立し、役割・対象版・期限の検査を通った回答だけ。Discord などの通知のボタンは、認証付きの Web 回答への誘導か、消費しない意思の記録に限る。認証の足りない回答は消費もロックもせず、拒否の理由を監査に残す。

選択肢ごとの扱い (C3)。

|現在の status|入力|次の status と副作用|
|---|---|---|
|open|許可 (検査を通過)|consumed。承認消費の束を保存する|
|open|拒否|denied。kick を作らない。フロー定義の拒否の遷移先へ進む|
|open|保留|open のまま。カードを残す。失敗も取消も作らない|
|open|期限の到達、または期限後に受領した回答|expired。フロー定義の期限切れの遷移先へ進む|
|open|拘束項目の変化|superseded。同じ取引で新版を open にする|
|consumed / denied|同じ人の同じ選択|変更なし。保存済みの結果を冪等に返す|
|consumed / denied|別の選択、または別の人の回答|変更なし。競合として拒否する (理由名は未採番)|
|expired / superseded|許可・拒否・保留|変更なし。拒否する。kick を作らない|
|どの status でも|取消要求|decision は変えない。§7.3.1 の取消意図の経路で、取消の権限検査を通れば常に受理する|

承認消費の直後に Cc が止まった場合の復旧は §7.3.2 の提案 C4、送った kick が受け付けられていなかった場合は §7.3.1 の提案 C5 に従う。

Cr のないソロ loopback を許す Cc 草案 D7 は既存の独立したローカル経路の論点とする。この新 transport では資格省略や自動降格を許さない。D7 を新経路にも適用するには AIFormat との別途合意が要る。

## 6. 共通メッセージ

### 6.1 同一性と表記

下記は CBOR の map の形。§3 の型と省略規則を適用。操作名は文書上の記号である。

- `Context={tenant:Id,project:Id,chain:Id,call:Id,parentCall?:Id}`。chain は一つの起点要求、call はその中の一回の呼出し。起点だけ parentCall なし。受信側は認証済みの範囲との一致を確認する。別要求で同じ run を継続しても chain は新規。
- `Target={pin:Pin,kick:Id,attempt:P}`。Pin は §4 の型で version=Version、revision=P、declRev=Hash、contractVersion=u16。Cc は kick から run と権限境界を引く。`Origin={by,root:Id,parent?:Id,run:Id,step:Id,flow:Id,flowRev:P}` は Cc が確定する。by は flow/session。step はステップ発生ごとの ID、root は最初の由来、parent は親 kick がある場合だけ必須。元の人・予定・事実通知は開始台帳に記録。サービスから返す由来は `{by:"kick",kick}`。run や次の状態を自己申告させない。
- `Snapshot={execution:Id,status,seq:P,observedAt:Time,effect,cancelPending:bool,resultId?:Id}`。execution は提供者が永続受付時に採番。seq は実行ごとの単調増加番号で、受付時 1。更新、進捗、取消受付、終端ごとに増やす。effect は none/committed/partial/unknown。resultId は終端だけ必須。時刻は観測情報。状態の新旧は seq で判定する。
- `Result={id:Id,origin,attempt:P,status,startedAt:Time,finishedAt:Time,effect,outcome?:Name,refs?:map,entities?:EntityState[],error?:Problem,cancelId?:Id}`。id は resultId と一致し、不変。startedAt は処理開始、未着手の終端では受付時刻を使う。EntityState は `{of:Name,entity:Id,revision:P,state:Name}`。成功なら outcome・refs・entities を必須とし、宣言と一致させる。空も明記。失敗なら `Problem={kind:Name,retryable:bool,retryAfterMs?:Ms}` 必須。kind は宣言した業務理由または §7 の共通理由。cancelled のみ cancelId 必須。error は failed だけに許す。timed_out は提供側の期限打切りの確定を表す。これらの終端では成功項目を付けない。失敗・中断時の残存効果は effect と監査証跡で示す。
- 成功応答は `{data:操作別map,chainState:Name,trace:Call[]}`。要求処理が正常でも業務が失敗し得る。受付後の失敗は Result に残す。要求の拒否は kind=error。認証前に対象の存在を返さない。

### 6.2 操作表

全要求に `ctx:Context`、Describe 以外に `target:Target` を含む。下表は追加分。全操作で応答の検証後にだけ Cc の記録を更新する。

|操作・向き|要求の追加キー|成功時の data と保証|
|---|---|---|
|Describe　Cc → サービス|`service:Service, wantedRev?:Hash`|`{catalog,declRev}`。指定なしは稼働中の公開版、指定ありは現に扱える固定版。別版の暗黙返却は禁止|
|Execute　Cc → サービス|`origin:Origin, idem:Id, inputHash:Hash, args:map, acceptBy:Time, deadline:Time, waitMs:Ms, approvalId?:Id, previousKick?:Id`|`{snapshot,result?}`。job は永続受付後に accepted を返せる。reply は原則その場で終端まで返す。上限時は現在の非終端も返す。終端なら必ず result を同封。既受付の再照合は最新の保存状態|
|GetStatus　Cc → サービス|`execution?:Id, minSeq?:U`|`{snapshot}`。受付応答消失時にも Target で検索できる。execution 指定時は一致必須。minSeq 未満の写しは使わず、正本が追いついていなければ NOT_READY。業務状態そのものを新規に読むには read 主題で別の Execute を出す|
|GetResult　Cc → サービス|`execution?:Id, resultId?:Id`|`{snapshot,result}`。確定した同一結果だけ。未終端は NOT_READY、保持終了は GONE。現在の閲覧権限を再検証する|
|Cancel　Cc → サービス|`execution:Id, cancelId:Id, expectedSeq:P, validUntil:Time, reason:Name, approvalId?:Id`|`{disposition,snapshot}`。disposition は requested/already-requested/already-terminal。停止依頼の受理と停止完了を区別。取消固有の権限・必要な許可を検査|
|ReportEvent　サービス → Cc|`origin:{by:"kick",kick}, eventId:Id, snapshot, kind, fact?:Fact, result?:Result`|`{eventId,receipt,throughSeq:U}`。receipt は stored/duplicate/buffered/stale。Cc が永続保存してから返す。throughSeq は連続して照合済みの版。不変の終端を検証できたら終端の seq まで進める (提案 C7、§7.3 の 2)。結果処理や次工程の完了を保証しない|

各要求の pin.contractVersion は外側の契約版に一致させる。pin.service は宣言の Service、pin.subject は Subject。初回 Execute は attempt=1 で previousKick を付けず、再試行 (attempt を増やす) と、未受付確定の後の再発行 (attempt を変えない。§7.3.1 の提案 C5) は previousKick 必須。Cancel の expectedSeq は、同一性に含めない条件値とする (§7.3.1 の提案 C7)。waitMs は宣言以下。approvalId はその操作に承認が必要なときだけ必須。args に業務本文や任意メタデータを隠さない。GetResult の resultId 不一致は PRECONDITION_FAILED。

ReportEvent.kind は accepted/running/cancel-requested/terminal。accepted と running は同名 status、cancel-requested は非終端かつ cancelPending=true、terminal は終端 status かつ cancelPending=false とする。result は terminal だけに必須。snapshot と result の status、effect、resultId と id、依頼との attempt、kick、対象を照合する。`Fact={subject:Subject,fields:map,entity?:EntityState}` は該当 action の events と Event.fields を検証し、of 指定時は entity 必須。通知に起因する進行を二重にしないよう、同じ kick の成功に伴う事実は終端に同梱し、そのステップでは Result の分岐を優先する。GetResult でも必要な業務状態と参照を復元できるようにする。

既存の relay 草案にある自発的な tell は kick のない別経路。初版の ReportEvent に架空の kick を入れない。既存の許可済み事実を Cc の入口で `(from,subject,key,entity,origin)` に正規化し、重複排除後に開始条件を判定する。外部由来は申告として記録し、実行者の本人証明に代用しない。新たにサービス間で独立通知を運ぶ場合は別の共通契約の合意が必要。


## 7. 状態、競合、復旧

### 7.1 誰が何を確定するか

|層|状態と根拠|
|---|---|
|提供側の実行|未受付 → accepted（永続予約）→ running（着手）→ succeeded / failed / cancelled / timed_out。accepted から直接終端も可。succeeded は宣言された結論を確定、failed は提供者が失敗を確定、cancelled は停止を確認、timed_out は提供者が実行上限で打ち切り、今後その試行の効果が増えないことを確認。終端は不変|
|Cc の kick 観測|prepared（未送信）、sent（送信開始）、accepted、running、unknown（現状未確認）、terminal（証明済み結果あり）。cancel は独立の intent として保持。unknown は提供側終端ではない。送らなかった kick と受け付けられなかった kick は、観測とは別の「処分」として withdrawn-before-send (送信前の撤回) と not-accepted (未受付確定、効果なし。提案 C5) を記録する。どちらも提供側の Result を作らない|
|Cc の run|running（進行）、waiting_person（本人・承認待ち。本人再認証待ち (提案 C4) と出版待ち (提案 C8) も、待ちの理由を付けてここに置く）、blocked（照合・修復待ち）、paused（人が停止）、cancelling（取消確認中）、completed / failed / cancelled / timed_out（終端）。現在のステップは別に持つ。待機・停止中も通知の保存と照合を続ける|
|業務対象|サービスの machines と改訂が正本。Cc の写しは不一致・断線・期限切れで unknown。終端の履歴と現在の可用性は分離する。個々の execution.seq と業務対象の revision やビルドの eventSeq は別系列|

以下は認証・認可を通った後の操作表。`A` は accepted/running、`T` は四つの終端、Ø は該当受付記録なし。取得不能と Ø を区別する。どの操作も表にない遷移を許さない。

|現在と入力|副作用、次状態|応答、再実行・復旧|
|---|---|---|
|全状態で Describe|実行状態変更なし|検証できた宣言。読取は再試行可。版不明は VERSION_UNSUPPORTED|
|Ø で Execute、期限・版・許可・前提成立|受付と一意予約、作業待ちを一括保存。A または T|保存後に返す。受付前の拒否は変更なし。送達不明なら照会|
|A/T で同じ Execute|同一内容なら変更なし。異なる内容では拒否|現状態または IDEM_CONFLICT。並行重複は一意制約の勝者を読取|
|A で着手・進捗・終端確定|状態・seq と送信待ちを同時更新。終端時は結果も保存|進捗は稼働の観測。部分反映や不明な効果は再実行不可、照合へ|
|A/T で GetStatus、GetResult|変更なし|Status は現状態。Result は A で NOT_READY、T で不変結果。現在の権限で読取を再試行可|
|Ø で状態・結果・取消、または記録の保持終了|変更なし|NOT_FOUND または GONE。失われた応答を未実行の証拠にしない。受付期限経過後に権威ある台帳と業務対象を照合。未受付と確かめた後の処分と再発行は §7.3.1 の提案 C5|
|A で Cancel、協調取消可かつ照合成功|cancelPending を立て seq を進める。停止が確認できれば cancelled。不可逆点を先に越えたら実際の終端を保持|requested。停止確認まで GetStatus。再受信は同一 cancelId を照合。取消不可は CANCEL_UNSUPPORTED|
|T で有効な Cancel|変更なし|already-terminal。GetResult で結論確認。別試行を止めない|
|全状態で無効・期限切れの Cancel|変更なし|STALE_CANCEL または FORBIDDEN。最新状態を読む。seq の不一致だけなら、同じ取消意図・許可・validUntil の範囲で Cc が同じ cancelId で出し直せる (提案 C7)。それ以外は新たな意思と許可を確認。期限だけ延長しない|
|Cc の現行 kick に ReportEvent|永続 inbox と観測を更新。有効な最初の終端のみ遷移候補|保存後 ACK。欠番・重複・旧試行は §7.3。出所不一致なら拒否|
|Cc の未登録 kick、取り違えた版・対象|run は進めない|ORIGIN_REJECTED。呼出者には他の run の存在を示さない|

Cc は `running → waiting_person / blocked / paused`、解決後に running へ戻る。blocked は人の判断を要する。復帰時には最新権限、固定版、期限、対象の前提を再評価する。停止中の確認済み結果は再開時に一度だけ消費する。通常の進行は run が running で取消意図がない場合だけ、`(stepInstanceId, stateRevision, activeKick, attempt)` を条件に更新する。stepInstanceId は Origin.step に対応し、再入場時は別 ID。書込中の通知は保留し、結果と照合してから再評価する。Ho 経由の PostgreSQL で受領、条件付き遷移、次の送信予定を一括確定する。人の判断の回答では、decision の消費、approvalId の採番、kick(prepared) の作成、送信予定を同じ束に含め、判断待ちからの復帰には §5.2.1 の組を使う (提案 C1・C2)。KVS は再構築できる写しだけに用いる。終端 run は再開しない。

### 7.2 同一要求と別試行

- Cc は送信前に run、step の発生番号、kick、root、parent、attempt、idem、入力参照、pin、期限、承認参照、送信予定を永続化する。`prepared → sent` を送信開始前に記録する。以降で障害があれば、未送信の可能性を含め unknown として照会する。送信済み Execute の無条件な outbox 再送は禁止。未受付確定の後の再発行は §7.3.1 の提案 C5 の規則 (新しい kick、previousKick 参照) だけで行い、同じ kick は再送しない。prepared の kick の acceptBy と deadline は送信権を取る時点で計算し直す。同じ時点で取消意図、権限、承認の期限、固定版を再検査し、承認の期限は延ばさない。
- 提供側の論理キーは `(tenant,project,認証済み依頼サービス,idem)`。一つの論理効果に一つの idem。`inputHash` は tenant、project、依頼者と実行主体の安定 ID、run、step の発生 ID、pin、args を §3.2 の規則で再計算した Hash。kick、試行番号、時刻、通信 ID、資格値は含めない。主体、入力、版が変われば同じ idem は拒否。`(論理キー,attempt)` と kick もそれぞれ一意にする。
- 提供側は対象版と受付行を直列化し、同じ試行の重複なら記録済み結果を返す。書込例では `(tenant,project,variant,commit,build,業務seq)` でも一意制約を掛け、同一内容を再登録しない。既存 hook と併用する場合にも同じ記録と照合する。既存 Cf の「古い seq を無視」は、要求どおりの成果物が保存済みという証明にはならない。
- 受付台帳、業務変更、確定結果、通知 outbox を可能な範囲で同じトランザクションに置く。外部の効果を跨ぐ場合は同じ論理キーで相手に照会できることを前提にし、確認不能なら処理を止める。予約後の作業者交代には永続化した世代を用い、旧作業者の遅いコミットを拒否。ネットワーク全体で exactly-once は主張しない。
- 新試行は直前の **failed、retryable=true、effect=none** を提供者と Cc が確認し、宣言とフロー双方で明示許可され、期限内の場合だけ。前の kick を previousKick に指定し、同じ idem・inputHash で attempt を 1 増やし、新しい kick を発行する。人の許可を再取得する。上限は宣言とフローと運用設定の最小値。待機はフローの backoff と retryAfterMs の長い方。条件不足、取消意図、期限超過は再試行せず失敗分岐か blocked。既存 Cf のビルド再実行をこの規則で自動化しない。受付に至らなかった kick の再発行はこの規則ではなく、attempt を増やさない §7.3.1 の提案 C5 に従う。
- retainMs は終端後に結果・冪等記録・照会用の対応を保持する下限。実行中は削除しない。再試行可能期間、通知の再送期間、許容切断期間、時計誤差の合計を上回ることを採用条件とする。期限後のキーは再利用せず、期限切れ要求を拒否し、消去済みを識別する最小記録を残す。上限を超える停止では blocked、監査と業務対象から人が照合する。

### 7.3 通知、再接続、取消の鮮度

1. ReportEvent は提供者の永続 outbox から同じ eventId・同じ内容で ACK まで再送する。Cc の一意キーは `(tenant,認証済み報告者,eventId)` と `(kick,attempt,execution,seq)`。同一内容なら duplicate。別内容の使い回しは EVENT_CONFLICT として隔離する。再送で変わる ctx や資格は比較から除く。
2. 受付応答より先に通知が着いても、保存済みの宛先・pin・kick・attempt を照合してから execution を一度だけ結び付ける。旧試行、古い seq、古い結果は記録のみ。欠番は buffered とし GetStatus と GetResult で穴を照合。権威ある snapshot で実行状態を前進できても、欠けた事実を作らない。必要な事実を版付き読取で復元できなければ blocked。後から異なる終端を受けたら最初の有効終端を維持し、競合を監査して後続の未実行処理を止める。不変の終端を検証できたら、それより小さい欠番は終端で解消済みとし、throughSeq を終端の seq まで進める。以後に届く小さい seq は receipt=stale で記録だけし、遷移にも refs にも使わない (提案 C7)。Cc から提供者への照会が不通の間、終端の ReportEvent を GetResult なしで遷移候補にしてよいかは未決 (§10.2 の U14)。
3. Cc の inbox、受領済み位置、結果、run 遷移、次の送信予定を一括保存する。順序待ちは inbox 保存の ACK であって処理済みの ACK ではない。提供者は保存 ACK 後に outbox 再送を止め、照合に必要な履歴を保持する。ACK 消失時も重複排除する。進捗だけではフローを進めない。
4. waitMs は応答観測の上限。acceptBy は遅延 Execute を**初回受付**できる最終時刻。deadline は処理の上限で `acceptBy ≤ deadline`、初回受付からの timeoutMs との早い方を適用。Cc は時刻差の許容値を差し引き、信頼できる時計がないときは新規の効果と取消を止める。観測上限、heartbeat 途絶、切断、Cc の deadline 経過では実行を失敗・停止と決めず unknown にして照会する。進捗で期限を自動延長しない。
5. 再接続は再認証、Describe で固定版の確認、未決 kick ごとの GetStatus、終端なら GetResult、対象版の再照合、通知の重複排除の順。再開前に revocation と権限を再検査。読取・通知の再送は遅延を増やし、上限回数と保持期限で打ち切って運用者へ通知する。自動再送の打切り後も、未達通知は明示して照合対象に残す。NOT_FOUND、台帳喪失、照会不能は元の Execute を出し直す理由にならない。acceptBy と時計の許容差を過ぎた NOT_FOUND を未受付確定とする条件と、その後の再発行は §7.3.1 の提案 C5。
6. Cancel は `target + execution + cancelId + expectedSeq + validUntil` に束縛する。初回適用は現在の試行・世代・seq と一致し、有効期間内で、取消権限が生きている場合だけ。人の許可が要るときは対象、理由、有効期限、cancelId に束縛した取消専用許可を取る。同じ cancelId の異なる内容は IDEM_CONFLICT で拒否。「異なる内容」は cancelId・対象・理由で判定し、expectedSeq は含めない (提案 C7、§7.3.1)。同一内容の再受信では再認可後に既存の受理事実と現状のみ返す。期限切れでは新たな停止動作をしない。受付後の処理は期限切れで撤回しない。進捗が先着した場合は読み直して再判断する。対象 execution 未確認時に一括停止しない。
7. 提供側は取消要求の保存と不可逆な業務確定を直列化する。先に確定した登録は succeeded、先に有効な取消が確定して効果を防げた場合は cancelled。効果の有無が不明なら終端を早まらず照合する。部分反映は partial として示し、補償は別の明示機能と別の許可を要する。

#### 7.3.1 キャンセル、失敗、期限切れ、未確認を分ける

> **写しの指定 (提案)**　本書の §7.3.1 と §7.3.2 は、[サービス中継の改訂案](service-relay.md) §6.10〜6.11 の写しで、正本は中継案とする。直すときは中継案を先に直し、同じ変更をここに入れる。2026-12-23 の時点で、見出しとこの注記を除き両者は同一。

**キャンセルは「やめる」という決定に従って処理を止めた結果。失敗は、実行した処理が目的を達成できなかった結果。** Cc はキャンセルの意図、サービスが確定した実行結果、Cc がどこまで観測できたかを別々に保存する。

|事実|実行の記録|Cc の扱い|
|---|---|---|
|取消操作を受けた|`cancelIntent=requested`。実行状態はそのまま|run を `cancelling` にし、新しい業務発行、再試行、代替実行を閉じる|
|取消要求を提供者が保存した|`cancelPending=true`。まだ accepted または running|停止確認を待つ。Cancel 自体の成功をジョブの成功や取消完了に換算しない|
|取消のため実際に停止した|`cancelled` と `cancelId`。業務エラーなし|取消経路へ進む。失敗件数、障害再試行の対象外|
|処理そのものが失敗した|`failed` と `error`。取消結果なし|失敗経路へ進む。取消と競合したときも失敗の証拠を残す|
|提供者自身が実行期限で処理を打ち切った|`timed_out`。期限による停止の証拠が必要|専用の期限切れ経路。失敗やキャンセルに読み替えない|
|応答待ち上限、切断、取消応答の消失|最後の確定状態を残し、Cc の観測を `unknown` にする|状態・結果の照会を続ける。未確認のまま終端を作らない|

`cancelId` は取消の対象となる実行ごとに Cc が発行し、run 全体の取消依頼 ID と対応付ける。取消が実際に成立した場合に限り Result に必須とする。取消中でも別の理由で終了した実行には取消 ID を履歴だけに残す。`fail` は本書で `failed` を指し、`cancelled` と別の列挙値である。

**取消手順**

1. Cc は操作権限、対象 run と工程版、必要な人の許可を検証する。取消 ID、理由、発行者、受付時刻、対象、停止すべき kick 一覧と発行停止を同じ更新で保存する。通常の送信担当は送信権を取る時点でもこの停止を確認する。すでに終端の run は変更しない。
2. 取消中は業務の再試行も代替起動も行わない。未送信のまま送信権を失効できたものは `withdrawn-before-send` と記録する。これは Cc の送信予定の処分であり、サービス側の Result を作らない。送達の可能性が少しでもあれば `kick + attempt` で GetStatus を呼ぶ。NOT_FOUND 一回で未実行を確定しない。
3. 実行中なら `Cancel(target, execution, cancelId, expectedSeq, validUntil, reason)` を出す。提供者は同じ試行・対象・権限・期限・最新 seq を照合し、取消の受付と不可逆な処理を直列化する。同じ ID で別内容は拒否。同一要求の再受信では再認可後に保存済みの受付事実と現状だけを返す。古い取消を後続の試行に引き継がない。
4. `CANCEL_UNSUPPORTED`、`STALE_CANCEL`、取消の認可拒否は Cancel への応答。元の処理に `failed` を付けない。実行の現状を照会し、必要なら新しい意思と許可を確認する。取消受付後に有効期限を過ぎても、受付済みの取消は撤回しない。長期未確認は `blocked` に移して取消意図を保持し、人に照合を引き継ぐ。
5. 終端は提供者の確定順で決める。登録済みなら `succeeded`、取消と独立に登録が失敗したら `failed`、取消が原因で止まったら `cancelled`。取消による作業者の終了例外だけを業務失敗としない。効果は `none / committed / partial / unknown` で別記し、取消で既存の登録が消えたとはみなさない。補償が必要なら別の明示機能と許可を要する。

**取消要求と人の判断の関係（提案 C3、LLM 作成の draft、本人未承認）**　判断カードの「取消要求」は判断 (decision) の消費ではなく、上の取消手順 1 の経路で受ける。decision が未回答・消費・拒否・期限切れ・置換のどれであっても、取消の権限検査を通れば常に受理し、取消意図を保存する。「回答済み」を理由に取消要求を落とさない。許可済みでまだ送っていない kick は取消で `withdrawn-before-send` とし、消費済みの承認は「未使用で失効」と記録する。送信済みなら取消手順 2〜3 に進む。取消意図の保存後に届いた許可は確定しない。期待値は、許可→取消と取消→許可では Execute 0 件、許可→送信済み→取消では Cancel の経路に入り、どの順でも取消意図が残ること。

**Cancel の出し直し（提案 C7、LLM 作成の draft、本人未承認）**　Cancel の同一性は `cancelId`、対象 (target と execution)、理由で判定する。`expectedSeq` は同一性に含めない条件値とする。進捗で seq が進んで `STALE_CANCEL` になったときは、取消意図・取消専用の許可・`validUntil` が同じで有効な間に限り、Cc が最新の seq を読み直して同じ `cancelId` で出し直せる。人の再操作は求めない。`validUntil` は出し直しで延ばさない。提供者は seq の不一致で拒否した要求を取消の受付として記録せず、状態も変えない。出し直しには回数の上限を置く (値は未決)。上限到達、期限切れ、別試行、権限の失効では出し直さず、新しい意思と許可を確認する。`expectedSeq` を必須から外す案もある。本提案は条件値として残す形で、どちらにするかは共通契約の採番時に決める。

**未受付確定の kick（提案 C5、LLM 作成の draft、本人未承認）**　送信を記録した kick が提供者に受け付けられていなかったと確かめられた場合、Cc 側の kick の処分として `not-accepted` (未受付確定、効果なし) を記録する。`withdrawn-before-send` と同じく Cc 側の処分で、サービス側の Result を作らず、失敗件数にも数えない。成立するのは次のどちらかだけ。

- `acceptBy` に時計の許容差を足した時刻を過ぎた後で、同じ永続台帳を持つ提供者が `kick + attempt` の GetStatus に NOT_FOUND を返した。`acceptBy` より前の NOT_FOUND、台帳の共有を確かめられない個体の応答、GONE、照会不能では成立せず、観測は unknown のまま。
- 提供者が受付前に `EXPIRED` または `APPROVAL_REQUIRED` で拒否し、それが同じ kick への認証済みの応答だと確かめられた。

取消中の run では、未受付確定の kick に Cancel を出す対象が無い。処分を記録して run の終端判定に進み、ほかに未決が無ければ `cancelled` (効果なし) にしてよい。取消中でない run の再発行は、次の規則だけで行う。

- 同じ kick は再送しない。同じ attempt・同じ idem・同じ inputHash で新しい kick を採番し、`previousKick` に処分済みの kick を指す。
- 新しい `acceptBy` と `deadline` は送信権を取る時点で計算し直す。処分、新しい kick、送信予定は一つの束で保存する。
- 提供者は `previousKick` に受付記録があれば新しい kick を受け付けず、その記録の現状を返す。遅れて届いた元の Execute には効果を足さない (`EXPIRED` か重複として拒否する。どの code で返すかは未採番の code と併せて未決)。
- 承認が要る工程で人に承認を取り直すかは、提案 C4 に従う。承認の kick への束縛は、処分と同じ束で新しい kick に付け替える。approvalId を引き継ぐか採番し直すかは、提供者による承認の独立検証方式と併せて決める (未決)。`APPROVAL_REQUIRED` での拒否は、C4 の再検査 (役割・対象版・inputHash・期限) を通してからでなければ再発行しない。
- 同じ attempt での再発行には回数の上限を置く (値は未決)。上限到達は `blocked`。

これは「failed・retryable=true・effect=none」のときの新試行 (attempt を増やす) とは別の規則で、試行回数には数えない。ほかの受付前の拒否 (認可の拒否、版の不一致など) は同じ内容の再発行では解消しないので、この規則を使わず、権限と版の再確認か人の判断へ回す。

**集計**　失敗・キャンセル・期限停止は確定結果 ID ごとに別の件数として集計する。要求の拒否、取消受付、観測不能、代替経路の利用は運用イベントとして別に記録する。進行中の不明件数は照合後に解消する。

**run の終端**　未決の実行と残存効果を全件照合する。最後の必須処理がすでに成功し完了条件を満たすなら `completed` とし、取消は間に合わなかったと記録する。提供側の失敗が確定して復旧不能なら `failed`、実行期限での停止が確定して完遂不能なら `timed_out`。取消が残りの工程を止めた場合は `cancelled` とし、先に成功した工程を残す。効果不明、部分反映の扱い未決、結果の矛盾は `blocked`。人の判断で事実を上書きしない。終端後の再開は後継 run にする。

|表示例|判定|
|---|---|
|登録前に取消が成立|キャンセル済み。登録なし|
|登録後、読み返し前に中止|ワークはキャンセル済み。登録は成功、読み返しは未実施|
|取消依頼と同時に登録の前提不一致が確定し、業務失敗の結果が届いた|登録失敗。取消依頼の履歴も残す|
|取消要求の応答が届かない|取消確認中。失敗通知・代替登録とも発行しない|

#### 7.3.2 障害時のフォールバック

障害のある工程だけを切り離し、無関係な run は継続する。切替の優先順は **同じ処理の観測を復旧 → 同一提供者の健全な接続へ切替 → 許可済みの代替読取 → 期限付きの参考表示 → 保留と人への引継ぎ**。新たな業務動作が許されないときも、独立に認可された結果照会・取消確認・通知の受領は続ける。

|障害|許す代替動作|止める条件・復帰の根拠|
|---|---|---|
|通知経路だけが切断|同じ固定版・kick・attempt で GetStatus。終端なら GetResult。提供側は未達通知を保存|照合済みの位置から再開。遅着した通知は一度だけ適用|
|サービスとの接続断|再認証し、同じ提供者・同じ pin・同じ永続台帳の別個体から照会。停止が確認できたときだけ Cc が Ex に起動を依頼|台帳共有や旧作業者の停止を証明できないときは新規書込を止める。二つの個体へ同時に発行しない|
|読取元が利用不能|開始時に固定した別の読取主題に限り、独立の認可を通して呼べる。同じ資源・世代・出力型・鮮度・証拠能力を検査する|要件未達のキャッシュは取得時刻と「参考値」を表示するだけ。承認、完了判定、次の書込には使わない|
|書込の応答消失、起動の成否不明|元の処理を台帳と業務キーで照合。未確認なら待機|別サービス・旧 API へ同じ書込を投げない。新試行は確定失敗かつ効果なしの場合に限る|
|Cc の停止・担当交代|Ho 経由で永続台帳、取消意図、送信予定、受領位置を復元。単一の実行担当が世代を更新して未決処理から照合|旧担当の更新を拒否できるまで発行停止。待機系を置く場合も D5 の本社 Cc の責任範囲内|
|Ho の KVS のみ喪失|写しを unknown とし、永続記録と提供者の版付き状態から再構築|古い写しで遷移しない。再構築済みの対象から復帰|
|Ho または PostgreSQL の書込不能|提供者が通知を保持。Cc は未保存の ACK、状態遷移、起動、新規実行を停止|DB 直結や KVS への正本切替はしない。取消の保存結果が不明なら受付未確認、未保存が確実なら未受付と表示し、復旧後に同じ取消 ID の有無を照合|
|Cr・権限・承認の確認不能|該当操作を停止。Cr 常時接続断では本人セッションを双方で即時失効|本人の再認証、再認可、必要な再承認を経る。サービス単独の権限、ソロモード、旧共有鍵への降格は禁止|

**復旧時の本人再認証（提案 C4、LLM 作成の draft、本人未承認）**　人の承認記録と、区間ごとの本人委譲を別のものとして扱う。承認記録は Cc の台帳に残る事実 (decision の消費と approvalId)。本人委譲は揮発する資格で、Cc は保存しない。

- Cr 断や Cc の再起動の後、委譲の無い `prepared` の kick は送らない。Cc のサービス資格で代わりに送ることもしない。
- その kick は、同じ decisionId の「本人再認証待ち」として同じカードで再表示する。カードは一枚のまま、run は `waiting_person`。承認は再消費せず、新しい decision も作らない。
- 再認証を求める相手は、Execute に付ける区間委譲の本人。ほかの人の再認証では送らない。
- 再認証の時点で、役割・対象版 (taskRevision と pin)・inputHash・期限を再検査する。一つでも合わなければ kick を未送信のまま処分し (`withdrawn-before-send`)、decision を置換または期限切れにして新しい判断へ回す。
- すべて合えば新しい区間委譲を受け、送信権を取る時点の検査を通してから一度だけ送る。

期待値は、承認消費の直後に Cc を止めて再起動したとき、再認証前は Execute 0 件・カード 1 枚、再認証後は Execute 1 件・効果 1 回。この提案は、承認記録が Cr 断の後も有効であることを前提にしている。上の表の「本人セッションを双方で即時失効」に消費済みの承認記録が含まれるか、承認者が操作者と別人のとき承認者の再認証も要るかは、Cr 所有者との合意が要る未決。有効でないと決まった場合は、再認証に加えて同じカードで承認を取り直す (旧 decision は置換)。既存 kick の GetStatus / GetResult を、本人の証明なしに Cc のサービス資格だけで出せるかも未決で、現行の文面は「サービス単独の権限への降格は禁止」の側に寄っている。

**切替の例**　ビルド b7 の登録応答が消失したら、同じ kick で状態と確定結果を照会する。参照用の写しに b7 があっても、今回の登録の結果だとは断定しない。反対に、状態照会だけが目的なら、許可した代替読取が同じ対象版の鮮度要件を満たす限り、観測元を明記して表示できる。

**切替規則**　フローの工程に任意の `fallback` を宣言する。省略時は代替業務の発行なし。`on` は発動を許す一時障害の集合、`readSubject` は任意の代替読取、`maxProbes` は照会回数上限、`backoffMs` は初回待ち、`budgetMs` は最初の障害からの総時間、`displayMaxAgeMs` は任意の参考表示期限。上限値は正整数。認可拒否、版不一致、業務上の否決、キャンセルは発動理由にできない。元の宣言と代替宣言を開始前に検証・固定し、代替から別の代替への連鎖は禁止する。

```yaml
# 例示値。build.record.read の通知欠落・経路障害に備える
fallback:
  "on": [event-gap, provider-unavailable]
  maxProbes: 4
  backoffMs: 1000
  budgetMs: 20000
  displayMaxAgeMs: 60000
```

この例では 1、2、4、8 秒の待ちを挟んで最大 4 回照会する。処理時間込みで総時間・元の期限・許可の期限のうち最も早い制限を守る。`readSubject` を省いたため別の業務は起動しない。元の実行期限後の結果照合は独立した読取権限と保持期限で管理する。再接続で消費済みの予算をリセットしない。

起動待ちの期限は切替で延ばさない。正式な業務結果を返せる読取先へ切り替える場合も、代替の親子関係と採用候補を台帳に先に記録する。元が書込なら業務の再実行を伴わない照会だけに限定する。送信済みの読取は同じ目的の新しい観測として区別する。

別経路を使う場合は Cc が元 kick、代替の子 kick、切替理由、使用版、試行数、経過時間、観測元を記録する。照会回数と業務再試行回数を混ぜない。切替中の遅延応答は元の工程版に照合し、確定済みの判断を再実行しない。二つの結果が食い違えば隔離する。復旧した主経路への切戻しは、認証・固定版・台帳・未決効果の一致を確認した後の新しい呼出しから行う。上限到達時は `blocked` にし、照合済み事項と再開条件を管制に示す。

### 7.4 エラーの優先順位と開示

上から順に判定する。同じ行では左から順とし、前提となる識別子がないときはその照合を行わない。認可済みの同一操作の重複照合は、初回受付向けの期限・承認消費・業務前提の検査より前に行う。再認可後の記録読取だけを許し、副作用は追加しない。失敗時は原則として対象変更なし。返してよいのは認証・認可済みの対象に関する固定理由、必要最小限の診断と再確認手段だけ。前段で失敗したら後段の対象を探さない。

|優先|条件と code 候補|retryable と復旧|
|---|---|---|
|1|§5 の切断条件、TRANSPORT_MALFORMED、TRANSPORT_OPERATION_UNKNOWN|既存番号の両エラーは 0。送達不明は別に照会|
|2|未対応版 VERSION_UNSUPPORTED、証明欠落・失効 UNAUTHENTICATED|0。正しい版または再認証が必要。対象情報なし|
|3|CBOR 不正は TRANSPORT_MALFORMED、型・必須性違反 INVALID_ARGUMENT|0。入力修正。項目名だけを許可範囲で返す|
|4|対象外 FORBIDDEN、承認欠落・不一致 APPROVAL_REQUIRED、通知元不一致 ORIGIN_REJECTED|0。権限・許可・出所を再確認。存在を漏らさない|
|5|宣言不一致 PIN_MISMATCH、初回期限切れ EXPIRED、IDEM_CONFLICT、EVENT_CONFLICT|0。照合、隔離、必要なら人の判断。元の結果を上書きしない|
|6|NOT_FOUND、GONE、STALE_CANCEL、CANCEL_UNSUPPORTED、対象条件の競合 PRECONDITION_FAILED|0。状態を再取得。書込を自動再発行しない|
|7|NOT_READY、過負荷 BUSY、一時的な照会不能 UNAVAILABLE|1 は同じ要求が待てば成立し得る場合だけ。読取・通知は制限内で再送。Execute は照会を先行し、§7.2 の規則を守る|
|8|受付後の業務失敗は宣言した Problem。共通理由 `authority-lost / interrupted / effect-uncertain` は再試行不可|実行結果として返す。効果・対象を照合し、残存効果があれば人が判断|

未登録の操作番号をサービスが自分で採番しない。未知の code は要求のエラーとして扱い、業務の failed を推定しない。 bit 0 を読み、状態契約と合わせて判断する。未知の Result.status、outcome、業務理由、通知種別は成功扱いせず blocked。Cc の `no_provider / ambiguous_provider / unknown` は Cc 内の理由名で、wire の正式番号ではない。


## 8. 実行例と完了判定

前提は demo の亜流 v2・ビルド b7・対象 commit が一致し、§3.3 の artifact が事前登録済みの保管物を指すこと。Cc の run r1 は `register → verify → completed`。register は本人の操作と reviewer の許可を待つ。verify は独立に許された読取で、発端が人のときは改めて対象宛ての本人証明を検査する。actor=service はサービス単独での実行を許し得るという最低条件に留まる。データ例の日時、ID、ハッシュは説明用。contractVersion を含む未採番値は記号で表す。

### 8.1 メッセージの具体化

下記は論理表記。`D` は §3.3 の宣言の declRev、`V` は合意後の共通契約版、`A` は §3.1 の artifact、`H` は §7.2 の計算値。`T`、`S1` などは map 全体を展開する略記。資格は図・例から除外した。

```text
T = {pin:{service:"conflux",subject:"build.record.register",version:"1.0.0",
          revision:12,declRev:D,contractVersion:V},kick:"k1",attempt:1}
Execute.params = {
  ctx:{tenant:"org",project:"demo",chain:"q1",call:"c1"},target:T,
  origin:{by:"flow",root:"root1",run:"r1",step:"register-1",flow:"record-build",flowRev:3},
  idem:"i1",inputHash:H,approvalId:"a1",
  args:{artifact:A,build:"b7",commit:A.commit,seq:41,variant:"v2"},
  acceptBy:"2026-12-22T10:00:03.000Z",deadline:"2026-12-22T10:00:30.000Z",waitMs:1000
}
S1 = {execution:"e1",status:"accepted",seq:1,observedAt:"2026-12-22T10:00:00.100Z",
      effect:"none",cancelPending:false}
Execute.response.data = {snapshot:S1}
GetStatus.params = {ctx:{tenant:"org",project:"demo",chain:"q2",call:"c2"},target:T}
Cancel.params = {ctx:{tenant:"org",project:"demo",chain:"qc",call:"cc1"},target:T,
                 execution:"e1",cancelId:"stop1",expectedSeq:1,
                 validUntil:"2026-12-22T10:00:02.000Z",reason:"operator-stop"}
```

Cancel は別の展開例。実際に running の seq=2 が先に確定していればこの取消は古い。次は取り消さずに登録が成功した場合。実行の seq=3、業務の seq=41、登録記録の revision=1 は互いに独立する。

```text
E = {of:"record",entity:"b7",revision:1,state:"registered"}
S3 = {execution:"e1",status:"succeeded",seq:3,observedAt:"2026-12-22T10:00:02.100Z",
      effect:"committed",cancelPending:false,resultId:"z1"}
R = {id:"z1",origin:{by:"kick",kick:"k1"},attempt:1,status:"succeeded",
     startedAt:"2026-12-22T10:00:00.200Z",finishedAt:"2026-12-22T10:00:02.100Z",
     effect:"committed",outcome:"recorded",refs:{artifact:A,seq:41},entities:[E]}
ReportEvent.params = {
  ctx:{tenant:"org",project:"demo",chain:"q3",call:"c3"},target:T,
  origin:{by:"kick",kick:"k1"},eventId:"ev3",kind:"terminal",snapshot:S3,result:R,
  fact:{subject:"build.record.registered",fields:{seq:41},entity:E}
}
ReportEvent.response.data = {eventId:"ev3",receipt:"stored",throughSeq:3}
GetResult.params = {ctx:{tenant:"org",project:"demo",chain:"q4",call:"c4"},
                    target:T,execution:"e1",resultId:"z1"}
GetResult.response.data = {snapshot:S3,result:R}
```

throughSeq=3 は 1・2 も確認済みの場合、または終端の seq=3 を検証して欠番を解消済みとした場合 (提案 C7)。`recorded` で verify に進めても run は未完了。Cc は別 kick k2 の `build.record.read` に同じ build、variant、commit を渡す。`ready` と同じ artifact の世代・ダイジェスト・seq が一致することを、定義済みの等値照合と証跡で確認する。pending または別世代なら前提を再確認し、登録を反復しない。本人確認が失効した場合は再認証まで待つ。

### 8.2 同期読取

```mermaid
sequenceDiagram
    participant C as Cc
    participant F as Conflux
    participant R as Cernere
    C->>F: Describe（登録済みリリース）
    F-->>C: Catalog と declRev
    C->>C: 固定版と権限を確認し k2 を予約
    C->>F: Execute build.record.read（k2）
    opt 本人由来
        F->>R: 本人証明の失効を確認
        R-->>F: 確認結果
    end
    F->>F: 対象版、現在の権限、成果物参照を照合
    F-->>C: 同じ requestId に一度だけ結果と trace
    C->>C: ready と対象一致で条件を判定
```

### 8.3 非同期登録

```mermaid
sequenceDiagram
    participant P as 操作者と承認者
    participant C as Cc
    participant F as Conflux
    P->>C: 本人操作と対象を固定した承認
    C->>C: 条件と許可を確認し k1 を保存
    C->>F: Execute build.record.register（k1）
    F->>F: 本人、認可、承認を独立検証して受付を永続化
    F-->>C: accepted e1 seq=1（Execute への唯一の応答）
    F->>C: ReportEvent running seq=2
    C-->>F: 永続保存した受領応答
    F->>F: 対象版と許可を再検査し登録、結果、通知を確定
    F->>C: ReportEvent terminal seq=3 recorded
    C->>C: 結果と次の verify を一度だけ保存
    C-->>F: 受領応答
    C->>F: 別の Execute で対象版を読む（k2）
    F-->>C: ready と参照
    C->>C: 完了条件と突き合わせて判定
```

### 8.4 切断と再接続

```mermaid
sequenceDiagram
    participant C as Cc
    participant F as Conflux
    C->>F: Execute k1
    F->>F: e1 を永続受付
    F--xC: accepted の応答が失われる
    C->>C: unknown を保存し進行を止める
    F->>F: 終端 z1 と送信待ちを保存
    C->>F: 新接続で再認証し Describe（固定版）
    F-->>C: 版の一致を確認
    C->>F: GetStatus（k1 と attempt、execution は省略）
    F-->>C: e1 succeeded seq=3 resultId=z1
    C->>F: GetResult（e1、z1）
    F-->>C: 保存済み結果
    C->>C: 結果と対象を照合し一度だけ遷移
    F->>C: 遅延した ReportEvent terminal z1
    C-->>F: 照合済みとして受領、再遷移なし
```

これらの図は業務順序を示す。各区間に §5 の検証を適用する。再認証や固定版の照合ができなければ後続へ進めない。サービス間の一時切断と Cr の常時セッション断を混同しない。

### 8.5 Cloud 実装セッションの一ワーク契約（追加決定）

**完了点は、対象の変更を正規経路で公開し、指定リポジトリのリモート main に含まれることを新たに実測して Cc に証跡を確定した時点**。実装開始からそこまでを同一 work とする。PR の提出、テストの緑表示、承認、ローカルのマージ、push の応答だけでは completed にしない。作業セッションが終了しても Cc が追跡を続ける。リリース、タグ、デプロイはこの完了判定に含めない。

**現物との境界**　Cc には既に `revisor-local-pr-submission` と `local-pr-merge-authorization` がある。Rv（Revisor）の通常経路はローカル PR を扱い、レビュー済みの squash commit を生成し、その正確な差分の最終検査を通して、Rv の GitHub App が base だけを push し、ローカル base と PR を更新する。`src/local-merge.mjs` には公開保留もある。したがって「マージ」「公開」「反映確認」を別々の事実として記録し、通知の到着順から推測しない。以下の主題と証跡ビューは**新規提案**で、既存 Rv の API 名・応答項目を保証しない。

#### 8.5.1 進行と再開

**Cloud からの正規搬送**　[Rv の README](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/README.md#L21-L23) と [local-workspace](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/spec/feature/local-workspace.md#L61-L66) では、Rv は既存のクリーンなローカルブランチの正確な SHA を記録し、固定したコミットを審査する。Rv 自身は Cloud の feature branch を fetch しない。提出前に、正規の搬送経路で Cloud 成果物を登録済みリポジトリに受け入れた側が発行する **搬送受領証（transferReceipt）** を必須とする。これは追加提案で、搬送方式の採用・稼働は未確認。正規経路がなければ blocked とし、作業ブランチの外部 push で代用しない。

**審査環境の前提**　各審査の開始前に [reviewScratchRoot](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/spec/feature/local-workspace.md#L68-L82) の実効先（空欄なら OS 一時領域）とそのボリュームの空き容量を読み取り、観測時刻と必要容量を満たすかを記録する。不足・確認不能は環境上の保留とし、コードの検査結果と区別する。設定や審査並列数の変更は別作業。運用環境での実測値は未確認。

|Cc の工程|必要な処理と証拠|進めない場合|
|---|---|---|
|implement → branch|Cloud で実装内容と提出する変更版を確定する。実装前に隔離用ブランチを必要とする既存規則も維持。repo、baseRef=main、baseSha、headRef、headSha を記録|作業ツリーの不整合、対象の曖昧さは blocked。通常経路で作業ブランチを外部に push しない|
|transfer → submit|受入側で成果物ダイジェスト、対象 repo、作業ツリーの clean 状態、ローカル ref の完全な SHA を照合して搬送受領証を発行。提出直前に再確認し、Rv が記録した提出時 SHA とも突き合わせる|受領証欠落、未コミット変更、ref 移動、SHA 不一致なら進めない。Cloud 側の修正ごとに新しい受領証が必要|
|submit → review|Cc が認証済み作業元と既存の提出規則を照合し、Rv ローカル PR の受付 ID と審査版を対応付ける。PR は提出済みの中間状態|受付不明なら既存 PR を照合し、重複提出しない。Cloud から正規の登録環境に到達できない場合は待機|
|review → correct → review|Rv が採用した検査計画、必須テスト、レビュー、指摘、残存ブロッカーを取得。修正が必要なら同じ work で修正し、更新した head と新しい審査版を記録して合格まで再審査|旧審査結果の流用は禁止。差分同一の rebase など Rv が規定上同等と認めた場合だけ、その根拠を保存して継承可能。資源上限で paused、判断不足は waiting_person。無限の自動再試行をしない|
|eligible → merge-publish|Rv の規定する全必須検査・リスク条件・権限・保護を満たした場合に限り、Rv 本来の自動マージと正規 push を追跡。必要なら人の許可を待つ。審査時と統合時の base、head、生成した squash SHA、最終検査、公開先と時刻を保存|Cc で独自に合格へ変換しない。Rv の reasons、必須確認・許可の不足、内容の変化、競合、公開保留・失敗を解消するまで未完了|
|verify-remote → completed|認可済みの読取で登録済み origin の `refs/heads/main` を push 後に新たに取得。下記の包含関係と全証跡を確認し、Cc で一度だけ完了を記録|読取不能、古い観測、別 repo・ref、包含不明、証跡不足は blocked。遅延なら上限内で再読取し、同じ push は再発行しない。absent と出版待ちの扱いは §8.5.4|

Rv の通常の自動判定と、Cc から人の権限で行う既存の merge 操作を区別する。後者は実在セッション由来の直近人間指示者、`merge_pr`、管理対象リポジトリなどの既存条件をすべて保持する。自動の基準外なら必ず必要な判断を待ち、Cc の許可やカタログ登録だけで Rv の審査、push 保護、最終検査、必要な人の判断を解除できない。Rv が自動で進める段で Cc が重ねてマージ操作を出さない。

**既存経路との不整合と移行 (未決。2026-12-23 レビュー反映)**　上の「既存条件をすべて保持」は、P0② の承認条件 (§5.2 の対象と版への束縛、期限、一回消費) と整合していない。移行の方針は決めていない。

- **人の権限によるマージ**　基準版 82e293a1 の `src/api/prs.ts` のマージ口は、申告された session_id について、session 行の実在、その session の inject 全期間から引いた直近の人間指示者、その人の `merge_pr`、対象 PR が管理下のプロジェクトであることを確かめる。判断カードは出ない。PR の審査版・審査済み HEAD・期限への束縛と一回消費は、この口には見当たらない。既存仕様 `spec/feature/local-pr-merge-authorization.md` は、API 全体が loopback 信頼境界で認証を持たないと書く。審査の後で HEAD や入力が変わったとき古い指示を拒めるかは、この口だけでは決まらない (Rv 側の判定は未確認)。選択肢は §10.2 の U9。
- **セッション終了時の自動提出**　82e293a1 の `src/bootstrap/core.ts` は `session.ended` で local PR を提出し、止めるのは設定 `admin.revisor_auto_submit_enabled` (既定 true) だけ。手動口 `POST /v1/prs/local` もある。どちらも搬送受領証の照合を通らない。「受領証が無ければ提出・審査を止める」(上の表、§11.3) は、これらの口の扱いを決めるまで成立しない。先にできた PR は work にも受領証にも結び付かない。選択肢は §10.2 の U10。
- **セッション由来の ask**　誰の権限で出すかが未定義 (中継案 §6.5、§10.2 の U11)。

#### 8.5.2 共通 IF への載せ方

提供者 `revisor` の宣言例を要約する。全主題で relay/self、永続重複排除を使う。新規の操作を承認済みとみなさない。

|主題候補・操作|入力（必須）|結論と出力（必須）|
|---|---|---|
|`review.change.submit`、Execute job|`work:id, change:id, base:commit, head:commit, transfer-receipt:id`。change は登録済み repo とローカル変更の不変参照|`submitted` で `pr:id, review:id`。完了するのは提出処理のみ。提出権限・本人条件は既存規則に従う|
|`review.evidence.read`、Execute reply|`work:id, pr:id, review:id`|`checking / changes-required / waiting-person / eligible / blocked` と `evidence:id, head:commit`。evidence は下記の版付き要約を指す|
|`publication.state.read`、Execute reply|`work:id, pr:id, review:id`|`pending / published / failed / unknown`（提案 C8 で台帳の pushState と揃えた。従来案は `pending / blocked / published`。対応は §8.5.4）。published のみ `merge:commit, pushed:commit, pushed-at:time, receipt:id` 必須（`pushed` は追加案）。公開済みの照会でマージや push を誘発しない|
|`publication.main.verify`、Execute reply|`work:id, change:id, pr:id, review:id, merge:commit, receipt:id, target:id`|`exact / contains / absent / unknown`。exact・contains・absent は `observed:commit, observed-at:time, proof:id` を返す。unknown は確認不能理由への参照。target は work に固定した repo・remote・完全な ref の登録 ID。receipt は Rv の公開受領証で、搬送受領証と区別する。対象は登録済み main の読取だけ|

ReportEvent は該当 kick の審査進捗や結果の到着を伝える。審査済みを知らせる独立の既存通知は再照会の契機にする。GetStatus / GetResult で追うのはその操作自体。`submitted` の確定後に PR の現在状態を調べるときは別 kick で `review.evidence.read` を使う。レビューの修正は新しい変更版への業務工程であり、同じ Execute を通信再送するものではない。修正回数の上限を持つ遷移として定義し、上限に達しても未達の work は完了させない。

要約の取得も宣言した読取だけで行う。例えば `review.evidence.item.read` は `evidence:id, item:id` を入力とし、固定した審査版の項目を一つ返す。`item` は審査計画が発行した ID だけを受け付ける。出力は `category:enum, name:id, revision:id, verdict:enum, observed-at:time, proof:id, next:id（任意）` とする。category は check/review/approval/blocker、verdict は passed/failed/pending/not-applicable/approved/denied/open/resolved のうち当該区分で宣言した値だけ。`first:id`（件数が正のとき必須）、`count:uint, plan:id` を `review.evidence.read` の出力に加える。件数超過、欠落、循環、版混在は未確認。Cc の共通処理は宣言で決めた出力をステップの証跡欄へ対応付ける。適用可否・承認・統合の判定は Rv に残し、Cc で Rv のゲートを再実装しない。

#### 8.5.3 Cc が保持する証跡

一つの work は一つの repo と公開目標に固定する。複数 repo を伴う依頼は work を分けて全件の完了を待つ。以下は Cc が所有する記録の型。未到達の工程は項目を欠落のままにし、その状態と理由を残す。完了判定に要る値を推定で補わない。

|記録|内容|
|---|---|
|同一性|`workId, runId, stepId, kick, taskId, sessionRef` は Id。workId は再開後も同じ。後継 run は前 run を参照。各ステップ発生と試行ごとに履歴を追記する|
|変更|`repoId:Id, repo:owner/name, baseRef, baseSha:Commit, headRef, headSha:Commit, integrationBaseSha:Commit`。ref は登録済みの値。提出、修正、統合で変化した SHA は各時点で保存|
|正規搬送|`transferReceiptId:Id, workId:Id, changeId:Id, artifactHash:Hash, routeId:Id, receiverId:Id, repoId:Id, localRef, cloudHeadSha:Commit, localHeadSha:Commit, clean:bool, receivedAt:Time`。受入側が確認した登録先の完全な ref と SHA を保存。受領証は不変とし、別の変更版に転用しない|
|審査|`prId:Id, reviewRevision:Id, reviewJobId:Id, reviewedHeadSha:Commit, planRef:Id, checks[], reviews[], approvals[], blockers[], logRefs:Id[]`。check/review は名前・対象版・結果・判定時刻・証跡 ID、approval は種類・権限根拠・対象版・決定・時刻・必要なら期限、blocker は理由・発生工程・解消状態・参照を持つ。適用外は Rv の計画根拠が必要。未実施を pass にしない|
|公開|`mergeCommitSha:Commit, mergedAt:Time, publicationId:Id, pushState, pushedAt:Time, pushedSha:Commit, targetId:Id, remoteId:Id, remoteRef`。pushState は pending/published/failed/unknown。時刻は Rv の確定記録。通知受信時刻・commit 日時で代用しない。pushedAt は push を実行した時刻ではなく、Rv が公開記録を更新した時刻である (§8.5.4)|
|実測と判定|`observedRepoId:Id, observedRemoteId:Id, observedRef, remoteHeadSha:Commit, verifiedAt:Time, relation, proofRef:Id, status, completedAt?:Time, decisionRef:Id`。relation は exact/contains/absent/unknown、status は §7 の run 状態に準じる。完了時だけ completedAt 必須。判定に使ったポリシー版と証跡一式の参照を保存|

詳細ログ、検査の生出力、認証情報は Cc に複製しない。Cc が持つのは進行判断に必要な要約と参照。Rv は審査・マージ・公開の事実、リモートは実測時の ref の根拠を所有する。Cc は版付き要約を検証して台帳に取り込む。Rv が提供していない必須証跡には提供側の追加契約が必要で、取得できるまで未確認にする。

**通常経路の完了条件**　同じ work の証跡を以下の順に突き合わせ、全項目とタスクの完了条件が成立したときだけ completed にする。証跡の欠落や食い違いは未完了とする。

1. **搬送と審査**　搬送受領証の対象・成果物・登録 ref が一致し、`clean=true` かつ `cloudHeadSha = localHeadSha = 提出時の headSha` を完全な SHA で確認する。`prId` は Rv の local PR ID。これと審査版・審査済み HEAD を結び付ける。Rv 内の修正や rebase で SHA が動いた場合は、提出時から最終審査対象までの対応と再審査または Rv 所定の継承根拠を要する。差分同等の判断で搬送時の SHA 照合を省略しない。
2. **審査と公開**　当該 local PR・有効な審査版・審査済み HEAD に対する必須テスト、レビュー、承認、最終検査が成立し、未解決のブロッカーがゼロであること。Rv の公開記録が同じ PR の正規 squash を示し、`pushState=published` かつ `pushedSha = mergeCommitSha` であること。元の HEAD と squash の SHA は別に記録する。
3. **公開と実測**　work に固定した repo・remote・完全な ref（通常は `refs/heads/main`）が公開先と観測先の双方で一致すること。push 後にキャッシュを使わず観測した remote tip が公開 squash と一致する（exact）か、その squash が tip の祖先である（contains）ことを、両 SHA、観測時刻、包含関係の証跡とともに保存する。比較不能は unknown とする。

再開時は Cc 台帳 → 搬送受領証と提出時の記録 → Rv の local PR・最新審査版・承認・マージ・公開記録 → リモート main の順に照合する。push 後に応答を失った場合もまず現状を読む。リモートに変更があっても正規公開の証跡が欠けていれば未確認。未確定のマージ・push は自動で重ねない。競合・テスト失敗なら修正工程へ戻す。未確認なら blocked、確定失敗による打切りなら failed。中止を依頼した場合は §7.3.1 に従い、未決の公開を必ず照合する。

**今回の Anatomia だけの例外**　合意済み GitHub フローで統合先を `feat/cpp-native` とする。対象 work に例外の根拠・repo・対象 ref を固定し、GitHub PR ID、当該経路の審査・承認・保護、統合 SHA と当該リモート ref の実測を記録する。この例外は本設計の Revisor 合格実績に算入しない。例外の統合完了と main 反映を別表示する。別 work、新たな Anatomia 作業、通常経路が使えない場合の代替には継承しない。

#### 8.5.4 出版の再照合、語彙、空差分（提案 C8、LLM 作成の draft、本人未承認）

**再照合の契機**　merged の通知は照合の契機に限り、公開の事実としては使わない (§8.5.2 の既存方針)。保留から公開済みへの遷移を Cc が知る手段を次のとおり提案する。

- Cc は、公開が pending の work ごとに次回の照会時刻を永続化し、`publication.state.read` を上限つきで定期的に読み直す。間隔と上限は未決。
- Cc の起動時に、未終端の work を台帳から全件照合する。
- 上限に達しても pending のままなら、blocked にしない。`waiting_person` の「出版待ち」として表示し、人の再照合操作を受ける。再照合は読取だけで、マージも push も誘発しない。
- 既存の通知巡回は照会の契機としてだけ使い、完了証跡の入力にしない。
- Rv が公開確定を通知するかは Rv 所有者の未決 (§10.2 の U6)。

根拠。レビューでの読取りでは、Rv 5def65e3 の `src/publish-pending.mjs` は保留を公開済みに引き上げるときに通知を送らない (本改訂では Rv のリポジトリを開いておらず、再確認していない)。Cc の draft PR #11 (49b432d9) の `native/src/pr/notices.cpp` の巡回は、種別を PR の status だけで決め、初回は種を作るだけで、種別が同じなら知らせない (本改訂で確認した)。merged のまま公開状態だけが変わっても、この巡回は差分を出さない。

**語彙の対応**

|Rv の事実|`publication.state.read` の結論|台帳の pushState|Cc の扱い|
|---|---|---|---|
|公開を保留している (Rv 現物の deferred)|pending|pending|出版待ち。上の定期再読取|
|正規 push と公開記録の更新が確定した|published|published|`publication.main.verify` へ進む|
|push が確定的に失敗した (保護違反など)|failed と理由|failed|修正工程へ戻すか人の判断。自動で push を重ねない|
|Rv が状態を答えられない、または照会できない|unknown、または要求のエラー|unknown|照会を続ける。上限の後は blocked|

従来案の結論 `blocked` には、台帳に対応する値が無かった。Rv 側で人の判断や保護条件の解消を待っていて push に進めない場合は、pending に理由を付けて返す案とする。`blocked` を残して意味を定義する案もあり、Rv 所有者と決める。レビューでの読取りでは Rv の現物は published と deferred の 2 値で、failed と unknown を返すには Rv 側の追加契約が要る。

**absent の遷移先**

|公開状態と `publication.main.verify` の結論|扱い|
|---|---|
|published で exact または contains|完了条件 3 を満たす|
|published で absent、再読取の上限内|反映の遅れとして再読取する。同じ push は再発行しない|
|published で absent、上限の後|「公開記録と実測の矛盾」として blocked。自動の再 push を禁止し、人の判断カードに上げる|
|published で unknown|blocked。確認不能の理由を残す|
|pending で absent|矛盾ではない。出版待ちを続ける|
|completed の後で、履歴の置換などにより absent を検出|完了は取り消さない。別の出来事として記録し、人に知らせる|

**空差分**　レビューでの読取りでは、Rv 5def65e3 は残りの差分がゼロのとき squash を作らずに base の SHA を返し、push を経ずに published と時刻を記録する (本改訂では再確認していない)。この場合、mergeCommitSha はこの PR の正規 squash を指さない。

- 通常経路の完了条件に、mergeCommitSha が integrationBaseSha と異なること、その親が integrationBaseSha であること、公開受領証がその squash を指すことを加える。
- 空差分は別の結論 (例: `already-landed`) として Rv が返す追加契約を求める。そのときは、内容が載っている commit と、その commit の公開記録を別に要求する。取れるまでは未確認とし、完了にしない。
- 審査を迂回したマージに由来するものは、通常経路の完了に数えない。

**時刻と順序**　台帳の pushedAt は、push を実行した時刻ではなく、Rv が公開記録を更新した時刻である (レビューでの読取り。空差分では push が無くても付く)。「push の後に観測した」ことは時刻の大小では示さず、因果で示す。verify は公開受領証の ID を入力に取り、その呼出しの後に新しく取得した結果であることを proof に含める (観測した ref の値、remote の登録 ID、祖先判定に使った二つの SHA と結果)。時刻は補助の記録にとどめる。

**証跡の取得元**　§8.5.3 の `mergedAt, publicationId, remoteId, remoteRef` を返す主題が §8.5.2 に無い。§8.5.3 は推定で補うことを禁じているので、書かれたとおりでは完了条件 2 を満たせない。案は、`publication.state.read` の published の出力に `merged-at:time, publication:id` を加え、remoteId と remoteRef は work に固定した target の登録から Cc が引くこと。`receipt` と publicationId が同じものかも含め、Rv 所有者と決める (§10.2 の U18)。

## 9. 一要求に由来する全呼出しの実行トレース

**一つの起点要求に、一つの応答時点を定める。** run 全体の履歴とは分ける。内部で同じ相手を二度呼んだら二行残す。後続の独立した ReportEvent や照会は新しい chain にし、過去の応答を書き換えない。

- `Call={call:Id,parentCall?:Id,from:Service,to:Service,req:View,res:Seen}`。View は `{operation:Id,subject?:Subject,resource?:Id,purpose?:Name}`、Seen は `{observed:false}` または `{observed:true,kind:response/error,summary:Name,code?:u16,ref?:Id}`。error のみ code 必須。表示用の operation 名と正式 wire 番号の対応は台帳で固定。summary は確認済みの結論や処理結果を表す。返却禁止部分は `redacted` として内容を省く。相手名自体を開示できない場合は from/to を省略した非開示形 `{call,parentCall?,redacted:true,req:{operation:"redacted"},res:{observed:bool}}` を用いる。
- 起点も一行とし、自分の res は返却内容の要約だけを記す。trace 自体を再帰的に含めない。chainState は `complete / in-progress / unknown / rejected / failed / cancelled / timed-out`。要求の目的が照会なら照会成功で complete になっても、その data.snapshot は running になり得る。Execute が受理だけなら in-progress。観測の打切りと提供側の timed_out は別。
- Cc は呼出しごとに送信した事実、親子、接続世代と requestId の対応を保持する。受信した下位 trace を call で併合し、時点を揃えて出力権限で再投影する。併合は同一 chain 内だけとし、親の存在、子への割当、実際の送信先、循環や重複の有無を検査する。子から戻らない場合も req を残す。未送信の予定、別要求、本文、資格、本人証明、承認内容、隠された処理内容は載せない。エラー時も認可後の実行チェーンがあれば diagnostics の一要素に `{chainState,trace}` を入れる。認証前の拒否は diagnostics を空にする。
- **下位応答の併合だけでは不十分**。下位がさらに別のサービスを呼んでから切断すると孫の req が消える。初版は業務呼出しを Cc で仲介し、実行中の下位呼出しも起点の集約側が観測できる契約に限定する。Cr の失効確認等も、その要求で実際に発生したサービス呼出しなら、非開示形を含め対応を保つ。事前に確立済みの常時接続の履歴は含めない。起点外での呼出しには送信・応答の観測を起点へ反映する仕組みが必要で、下位の応答本文だけに依存する構成は不合格。方式未確定の経路は本契約の実行対象にしない。
- 送信前に最大呼出し数（起点を含め 64 以下）・各射影の上限・結果本体・固定部から無圧縮時の最大長を見積もる。上限内に収められないフローは検証時に拒否し、実行時も予算を超える子を開始しない。既実行の行を捨てたり、別要求で残りを取りに行かせたりしない。

以下の二例は登録の本人操作とは独立した、照会権限を与えられた監視処理である。Cc が許可済みの自動処理として一つの状態照合要求を出し、担当サービスに GetStatus を行った例と、同じ業務を Cc の一回の照合処理で GetResult まで確認する例。後者の起点は Cc の内部照合処理であり、新しい wire operation は導入しない。

**単一の GetStatus の応答**（結果の観測とは独立）。

```json
{
  "data":{"snapshot":{"execution":"e1","status":"running","seq":2,
    "observedAt":"2026-12-22T10:00:01.000Z","effect":"none","cancelPending":false}},
  "chainState":"complete",
  "trace":[{"call":"c2","from":"concordia","to":"conflux",
    "req":{"operation":"GetStatus","subject":"build.record.register","resource":"b7"},
    "res":{"observed":true,"kind":"response","summary":"running","ref":"e1"}}]
}
```

**Cc が受けた一つの照合要求に対する応答例**。この例ではサービス自身の資格で照会でき、他の呼出しは発生しなかったと仮定する。先行の GetStatus は終端を示したが GetResult はまだ返っていない。実行の終了は確認済みでも、Cc が結果内容を確認して次へ進む段階には達していない。

```json
{
  "data":{"run":"r1","step":"register-1","evidence":"awaiting-result"},
  "chainState":"in-progress",
  "trace":[
    {"call":"p1","from":"concordia","to":"concordia",
     "req":{"operation":"reconcile","resource":"r1","purpose":"verify-result"},
     "res":{"observed":true,"kind":"response","summary":"awaiting-result"}},
    {"call":"p2","parentCall":"p1","from":"concordia","to":"conflux",
     "req":{"operation":"GetStatus","resource":"b7","subject":"build.record.register"},
     "res":{"observed":true,"kind":"response","summary":"succeeded","ref":"z1"}},
    {"call":"p3","parentCall":"p1","from":"concordia","to":"conflux",
     "req":{"operation":"GetResult","resource":"b7","subject":"build.record.register"},
     "res":{"observed":false}}
  ]
}
```

択一の正常例では、同じ一度の返却前に p3 が届く。p3.res は `{"observed":true,"kind":"response","summary":"recorded","ref":"z1"}`、p1.res.summary と data.evidence は `verified`、chainState は `complete`。これは二度目の応答を送る指示ではない。待ち上限が先なら上の内容を一度返し、遅着した結果は台帳だけに反映する。


**本人操作を含む多段の例**。Cc が Cf に発行した一つの read を起点とし、Cf が本人証明を Cr に照会した場合の trace 抜粋。Cr の操作名は表示用の仮称。証明値や利用者 ID は表示しない。下位の結果は起点の閲覧範囲で再判定する。

```json
{
  "chainState":"complete",
  "trace":[
    {"call":"r0","from":"concordia","to":"conflux",
     "req":{"operation":"Execute","subject":"build.record.read","resource":"b7"},
     "res":{"observed":true,"kind":"response","summary":"ready","ref":"obj-28"}},
    {"call":"r1","parentCall":"r0","from":"conflux","to":"cernere",
     "req":{"operation":"checkSubject","purpose":"revocation-check"},
     "res":{"observed":true,"kind":"response","summary":"valid"}}
  ]
}
```

## 10. 差分と判断事項

### 10.1 既存案から変える箇所

|参照点|今回の提案|移行に必要な判断|
|---|---|---|
|Cc relay D1〜D19、§5〜6|主題、run・kick、由来、機能の提供者管理を維持。会話の型をサービス自身が Describe で公開し Cc が収集。Ex は起動・監視・観測事実の受渡しに限定|草案の `relay:` と二重管理しない。停止中の事前検査用に同じ宣言をリリース成果物として配るか|
|Cc relay D7・D19|改訂案は、D7 のトークン省略を既存の loopback 経路に限り、D19 の blocked 時に人が選べる操作から出し直しと行き先の選択を外した。決定の原文ではなく、草案の具体化の変更|本人の追認 (§10.2 の U4)|
|Cc relay §7|`ask → Execute`、`answer → response`、`result → ReportEvent / GetResult`、`ack → 保存済みの response`、`cancel → Cancel`。`identify.declRev` は Describe に移す。接続時トークンと JSON/WS の案を AIFormat の毎要求検証・非圧縮バイナリへ改める|256 KiB など草案の値は transport の正式上限にしない。tell・全体 state/resync は個別実行照会と別に定義する|
|Cc relay §6.4、§6.8〜9|取消の送信と確定を分離。unknown の再送禁止を維持。失敗後の再試行には「効果なし」を追加。Ex の終了コードだけでは登録や業務完了を判定しない|旧版の照会寿命と Ex による代理報告・権限・証跡を合意する|
|Actio と Cc v3|従来のタスク状態・履歴は旧経路の記録として維持。新経路で Actio が担うのはゴール・前提・完了条件。新 run の正本は Cc だけ|既存 run を旧経路で完走させる境界、条件の版付き読取、重複起動防止を決める|
|Rv のローカル PR と通常公開|Cc が提出以降の work を追い、必須の承認・検査、正規 push、リモート main の実測を一組にして判定する。Rv の詳細ログは参照する|審査版・公開時刻・包含証拠の取得契約と、今回の Anatomia だけの例外記録を合意する。既存の自動提出・手動口・人の権限によるマージの扱いを決める (§8.5.1、U9・U10)|
|Nx、Li|貸出、セッションの親子、在席、既存の結果 ACK を共通契約とは別に維持。将来は提供者側が許可済みの狭い機能だけ対応付ける|Nx ルートの Ex 定義は確認できず、サービスコードを推定しない。Cc 側貸出契約と両端試験の確認まで有効化しない|
|Cf、既存の共通契約|登録は既存ビルドの確認済み成功に限定。Cf の URI と新参照の対応は Cf 側。Anatomia/Praeforma の UX 読取など既存の固有契約はそのまま参照する|既存番号とエラーを流用しない。旧 hook と新経路が同一効果を二重適用しない切替単位を決める|

### 10.2 実装前に決めること

|判断者|決めること|決まるまでの扱い|
|---|---|---|
|AIFormat と参加サービス|共通契約の掲載場所、契約番号、6 operation と各 code・retryable、対応版、最大フレーム長、ALPN、port、ping、厳格な CBOR 検査|番号や通信設定を仮のまま配備しない|
|Cr と各サービス|相互認証鍵、接続と資格の対応、serviceAuth、本人委譲・失効照会の形式、承認の独立検証、D7 との整合|本人確認・承認を満たさない機能を有効化しない|
|Cc と各提供者|下位未応答時の全呼出し観測、最大呼出し数、結果上限、保存先、保持と削除、切断・時計ずれ・再送の上限、複製間の一意性|全 trace と重複防止を保証できる範囲だけ試験する|
|Cc・Actio・業務責任者|条件の版管理、担当 role と職務分離、待機解除手順、旧フローの移行境界|不明な条件は人の判断待ち。並行書込をしない|
|提供者・Ex|宣言のリリース証跡、旧版提供期間、代理報告の検証、成果物の世代・ダイジェスト、既存 API との対応|未登録の対象・公開元・機能・保管先は拒否|

以下は 2026-12-23 のレビュー反映で足した判断待ち。どれも決めていない。選択肢と帰結の本文は [中継案](service-relay.md) §13.1 の同じ U 番号を正本とし、ここには要約を置く。「決まるまでの扱い」は安全側の暫定案 (提案)。

|判断者|決めること|決まるまでの扱い|
|---|---|---|
|本人|U1 C++23 正本の方針 (本人の指示) を満たす実装基点。【決定済み】本人が 2026-12-24 に決定: PR #11 を main に入れ、そのあとで C++23 にする。以下は決定前の選択肢。(A) main の Node / TS で P0 を通す (指示に反し、方針を改めない限り採れない)、(B) C++ 枝を承認し C++23 にして基点にする、(C) 契約と fixture だけ先行する|基点に依存する本体実装を始めない。契約と fixture は進められる|
|本人|U2 台帳の保存先と D18 の範囲。(A) 既存 Cc ストアに直結、(B) Horreum 経由、(C) 永続化ポートを切り既存ストアを暫定アダプタにする|直結禁止は D18 の原文ではなく草案の具体化として扱う。保存先を仮に固定しない|
|本人|U3 run の正本。(A) Cc、(B) Nexus|本書は Cc を前提にした提案のまま。Nexus 案なら §2 と §7.1 を書き直す|
|本人|U4 D7・D19 の狭め方と、§8.5 の「追加決定」の追認|D1〜D19 と同列の決定として扱わない|
|Cr 所有者、本人|U5 承認記録が Cr 断の後も有効か (C4)。(A) 有効、(B) 無効で承認を取り直す|承認つきの書込の復旧を実サービスで有効にしない|
|Rv 所有者|U6 公開確定を Rv が通知するか (C8)。(A) 通知する、(B) Cc の定期再読取と人の再照合だけ|出版待ちは定期再読取と人の再照合で拾う|
|本人|U7 並列の範囲 (C9)。(A) 推奨案: P0 は逐次だけ、(B) P0 に含め G0 で契約を先に決める|並列と合流を P0 の合格条件と QA ケースに入れない|
|本人、Cr 所有者|U8 tenant の正本と取得元 (C10)。(A) Cernere の組織、(B) Cc の既存の組織範囲、(C) P0 は単一の固定値|各担当が別々の値を仮置きしない|
|本人、Rv 所有者|U9 人の権限によるマージ。(A) 既存条件を下限に判断カードの承認を足す、(B) P0 の対象外と明記、(C) 現状のまま|P0② の承認を満たしたマージとして数えない|
|本人、Rv 所有者|U10 セッション終了時の自動提出。(A) work 所属を自動提出の対象外にする、(B) work が既存 PR を受領証と突き合わせて採否を決める、(C) 現状のまま|受領証と結び付かない PR を work の証跡に採用しない|
|本人|U11 セッション由来の ask の権限主体。(A) セッション主体の型と主題の上限を定める、(B) 人由来として本人証明を求める、(C) P0 では扱わない|新しい共通経路で有効にしない|
|本人、Cr 所有者|U12 通知経由の回答 (C6) とソロ運用での承認。通知は Web への誘導だけか、消費しない意思の記録か。ソロでは不可のままか、別の合意か|通知だけの回答で判断を消費しない|
|本人、Cr 所有者、各提供者|U13 既存 kick の照会の権限。(A) Cc のサービス資格と kick の束縛だけで可、(B) 本人の証明を要する|現行の文面 (降格の禁止) に従い、本人の証明なしに照会しない|
|Cc と各提供者|U14 終端の ReportEvent を単独で遷移候補にできるか。(A) 検証が通れば単独で可、(B) GetResult を必須にする|GetResult で確かめてから遷移する|
|各提供者、Cc|U15 後継 run による確定済み登録の引継ぎ。業務キーの一意制約の必須化、同値同内容の応答の形、読取での引継ぎ手順|後継 run は登録を出し直さず、読取で確かめる|
|Cr 所有者と各サービス|U16 承認の独立検証方式。条件案: Cc 再起動後も成立、検証の呼出しがトレースに載る、受付前の期限切れの後始末が決まっている|承認つきの書込を実サービスで有効にしない。判断カードの試験は合成提供者と試験用の検証器に限る|
|本人、Actio 所有者|U17 新旧経路の切替境界。単一書込者、旧 run の完走、Actio への書込の停止点、注入文言の更新を (A) G0 で決める、(B) P1 に回す|同じ対象に新旧二つの書込者を置かない|
|Rv 所有者、Cc|U18 出版の証跡の取得元 (§8.5.4)|取得元の無い項目は未確認のまま残す|

**採用順の提案**　まず人工データで宣言とフローだけを検査する。次に読取専用の結果を旧経路と比較し、登録については保存済みイベントをオフラインで再生して判断を比較する。一対象一書込者を守り、未決 kick が解消した境界で切り替える。不一致時は新規受付を止め、既存 pin で照合し、旧経路の再開前に適用済み効果を突き合わせる。これは将来の手順であり、今回の作業で実施したのは文書の検査まで。

## 11. 反例による確認とレビュー観点

### 11.1 設計を崩す例と修正

|反例|誤った帰結|設計に入れた防止策|
|---|---|---|
|同じ subject が別の提供者から追加された|先着や新しい方へ切替|新規解決を停止。実行中の宛先は固定。旧版が確かめられなければ停止|
|受付直後に Cc が落ち、再起動で送信予定が残る|同じ処理を再投入|送信開始を先に保存し、kick から状態を再取得。NOT_FOUND でも未実行と断定しない|
|再試行で同じ idem を使う|前回の失敗しか返らない、または二重登録|論理効果と試行を別キーにし、直前の安全な失敗を照合。業務キーでも一意化|
|完了通知が受付応答より早い、別の接続で requestId が同じ|進行を戻す、別 run に混ぜる|接続世代、kick、attempt、execution、seq を用途別に検査|
|承認後にタスクや成果物の世代だけ変わる|旧承認で別の内容を確定|taskRevision、inputHash、pin、世代と対象を固定し、直前に再確認|
|取消要求を受け取る前に登録が確定|登録済みなのに cancelled|提供側で確定順を直列化。結果と残存効果を別々に保つ|
|旧版で成功、対象版で成果物なし|過去の成功を表示|対象版と世代を読取で一致確認。別版での代替禁止|
|下位が別サービスを呼んだ後に切断|起点の trace から呼出しが欠落|子の送信観測を集約側へ反映できることを採用条件に追加|
|Cr 切断後に再接続し、古い許可を提示|失効した本人を復活|双方で即失効、本人の再認証と許可の再検証。権限の自動降格禁止|
|承認を消費した直後に Cc が落ちる|承認だけ残って再開できない、または同時回答で二重に発行|承認消費の束 (提案 C1) と、同じ decision での本人再認証待ち (提案 C4)|
|送信を記録した kick が実際には届いていない|永久に blocked、または同じ kick を再送|未受付確定の処分と、新しい kick での再発行 (提案 C5)|

### 11.2 レビュー用チェックリスト

以下は設計承認・後続の適合試験で判定する項目。実機合格を示す印は付けていない。

- [ ] **責任**　Actio に進行状態を書かなくても Cc が再起動から run と未決 kick を復元できる。サービスの事実で Cc の run を直接上書きできない。
- [ ] **拡張**　登録済みの新しい読取主題を加えても Cc にサービス別の分岐が増えない。説明文や未登録主題から処理が始まらない。
- [ ] **宣言**　必須欠落、未知の型、重複、壊れた参照、競合コード、同版別内容、任意出力から必須入力への接続を拒否する。
- [ ] **版固定**　更新・廃止・失効の各場合に新規受付と旧結果照会を区別する。実行中の版差し替えを拒否する。
- [ ] **通信**　未採番の値を送らない。未認証の CBOR 解析、重複キー、余剰 bytes、圧縮、不正な長さ、接続世代混同をテストする。
- [ ] **権限**　サービス認証、本人委譲、対象別認可、人間承認を一つずつ欠落させ、各段で拒否を確認する。Cr 切断、承認再利用、取消の古い許可、別 tenant の参照を含む。
- [ ] **判断と承認**　承認消費の直後の停止、同時回答 (同じ選択と別の選択)、待機中の版の変更、通知だけの回答、許可と取消要求の三つの順序を試し、kick が一つ以下で、取消意図が失われないことを確認する (提案 C1〜C4・C6)。
- [ ] **実行**　承認消費の直後・受付前後・業務確定前後・ACK 前後で停止し、二重効果ゼロ、終端の単一性、照合不能時の停止を確認する。
- [ ] **順序**　逆順・欠番・同一通知の再送・同一 ID の内容違い・旧試行・競合終端を区別する。取消の前後で成功と停止の双方を確認する。
- [ ] **取消と障害の分離**　未送信の撤回、取消成立、業務失敗、実行期限、応答消失を別々に検査し、失敗件数と再試行の可否を照合する。
- [ ] **フォールバック**　通知欠落、読取先の障害、Ho 断、復旧時の遅着を試す。書込の再発行なし、期限切れの参考値による完了なし、復帰後の二重遷移なしを確認する。
- [ ] **トレース**　同じサービスを複数回呼ぶ場合も req/res の全対を一度だけ返す。下位の未観測、全体状態、非開示、遅延応答、無圧縮時の最大長を検証する。
- [ ] **業務**　Cf の対象違い、成功のみで成果物なし、別世代、失効した参照、重複 hook で誤完了や再登録がない。
- [ ] **移行**　既存経路の所有者と新規書込者を一意にし、Nx の両端、Ex の代理報告、Cr の本人失効照会が確認されるまで未確認経路を使わない。

### 11.3 Cloud 実装ワークの受入条件

以下は後続の判定試験で使うケース。通常経路の各例で、記載した条件以外の必須証跡は成立しているものとする。

|ケース|期待する判定|
|---|---|
|搬送受領証がない、作業ツリーが clean でない、または提出時に登録 ref の SHA が変わった|提出・審査の進行を止める。別の審査済み HEAD や local PR ID の証跡も流用不可|
|wrong target。正規 squash が別 repo、別 remote、または同じ remote の別 ref に含まれる|未完了。SHA が一致しても対象の不一致を優先する|
|GitHub の未マージ PR に試行 merge SHA がある|未完了。Rv の local PR に対応する正規 squash の公開証跡として採用しない|
|notice-only の CI が緑で、Rv では未公開|未完了。通知の成功で審査・公開・反映の記録を補わない|
|正規 squash の公開後に対象ブランチが進み、その squash が実測した tip の祖先|contains と包含証拠を保存して完了。逆向きの祖先関係や比較不能は不合格|
|公開が保留のまま再読取の上限に達し、その後で人が公開した|blocked にせず出版待ちで残る。再照合で published を読み、verify に進む。push は重ねない (提案 C8)|
|Rv は published と答え、実測は上限の後も absent|公開記録と実測の矛盾として blocked。自動の再 push なし (提案 C8)|
|残りの差分がゼロで base の SHA が返った|通常経路の完了にしない。内容が載った commit とその公開記録が取れるまで未確認 (提案 C8)|

- [ ] 審査前に reviewScratchRoot の実効先と空き容量を確認し、不足または未確認を環境上の保留として記録する。設定と審査並列数には変更を加えない。
- [ ] 一つの work で実装、ローカルブランチの確定、Rv 提出、修正と再審査、規定を満たしたマージ・正規 push、リモート main の実測まで追える。PR 番号だけでは完了できない。
- [ ] テスト失敗、審査版の更新、許可不足、競合、公開保留、push 失敗、リモート照会不能の各ケースで未完了の理由と次の確認先が残る。旧 head の合格を誤用しない。
- [ ] 公開直後に Cc が停止しても、再開時に Rv の証跡とリモートを照合し、二重提出・二重マージ・二重 push を防ぐ。ローカルのみの成功を完了としない。
- [ ] 公開 SHA と実測先端が一致する例、後続コミットに包含される例、別履歴で含まれない例のうち、前二者のみが反映確認を通過する。全必須証跡がなければ completed にならない。
- [ ] 今回の Anatomia のみ合意済み GitHub フローと `feat/cpp-native` の実測で判定する。main 反映済みとは記録せず、Rv 合格実績にも算入しない。通常の Rv 保護や他の work に例外が波及しない。

## 12. 確認資料

2026-12-22 UTC に GitHub の各 main を解決し、同じコミットで再照合した。リンクは確認した版に固定。サービスコードは各リポの起動定義に照合し、`concordia / actio / lictor / excubitor / conflux / cernere / revisor` を確認した。一つのリポに複数コードがあり得る。資料は確認根拠であり、本提案を既存の合意として扱わない。

- **AIFormat** `2aaddb03da72`　[RULE.md](https://github.com/LUDIARS/AIFormat/blob/2aaddb03da7242c9af3e522b4684fc627c9b3878/RULE.md)、[protocol/README.md](https://github.com/LUDIARS/AIFormat/blob/2aaddb03da7242c9af3e522b4684fc627c9b3878/protocol/README.md)、[protocol/common-identifiers.md](https://github.com/LUDIARS/AIFormat/blob/2aaddb03da7242c9af3e522b4684fc627c9b3878/protocol/common-identifiers.md)、[protocol/service-transport.md](https://github.com/LUDIARS/AIFormat/blob/2aaddb03da7242c9af3e522b4684fc627c9b3878/protocol/service-transport.md)、[FORMAT_SPEC.md](https://github.com/LUDIARS/AIFormat/blob/2aaddb03da7242c9af3e522b4684fc627c9b3878/FORMAT_SPEC.md)、[FORMAT_AUTH.md](https://github.com/LUDIARS/AIFormat/blob/2aaddb03da7242c9af3e522b4684fc627c9b3878/FORMAT_AUTH.md)、[protocol/ux-reference-read-contract.md](https://github.com/LUDIARS/AIFormat/blob/2aaddb03da7242c9af3e522b4684fc627c9b3878/protocol/ux-reference-read-contract.md)

- **Concordia** `0cbb1d3306f4`　[spec/feature/local-pr-merge-authorization.md](https://github.com/LUDIARS/Concordia/blob/0cbb1d3306f41298d135f1f0eeb9d8c982e25bed/spec/feature/local-pr-merge-authorization.md)、[spec/feature/revisor-local-pr-submission.md](https://github.com/LUDIARS/Concordia/blob/0cbb1d3306f41298d135f1f0eeb9d8c982e25bed/spec/feature/revisor-local-pr-submission.md)、[spec/design/service-relay.md](https://github.com/LUDIARS/Concordia/blob/0cbb1d3306f41298d135f1f0eeb9d8c982e25bed/spec/design/service-relay.md)、[spec/design/hub-status.md](https://github.com/LUDIARS/Concordia/blob/0cbb1d3306f41298d135f1f0eeb9d8c982e25bed/spec/design/hub-status.md)、[spec/feature/task-workflow-v3.md](https://github.com/LUDIARS/Concordia/blob/0cbb1d3306f41298d135f1f0eeb9d8c982e25bed/spec/feature/task-workflow-v3.md)、[spec/plan/2026-12-14-nexus-split.md](https://github.com/LUDIARS/Concordia/blob/0cbb1d3306f41298d135f1f0eeb9d8c982e25bed/spec/plan/2026-12-14-nexus-split.md)、[src/gen5-flow/domain/steps.ts](https://github.com/LUDIARS/Concordia/blob/0cbb1d3306f41298d135f1f0eeb9d8c982e25bed/src/gen5-flow/domain/steps.ts)、[src/gen5-flow/application/driver.ts](https://github.com/LUDIARS/Concordia/blob/0cbb1d3306f41298d135f1f0eeb9d8c982e25bed/src/gen5-flow/application/driver.ts)、[src/federation/protocol.ts](https://github.com/LUDIARS/Concordia/blob/0cbb1d3306f41298d135f1f0eeb9d8c982e25bed/src/federation/protocol.ts)、[excubitor.catalog.yaml](https://github.com/LUDIARS/Concordia/blob/0cbb1d3306f41298d135f1f0eeb9d8c982e25bed/excubitor.catalog.yaml)

- **追加照合**　[Concordia の D1〜D19](https://github.com/LUDIARS/Concordia/blob/82e293a143497388c091a13be050e479002a5fff/spec/design/service-relay.md)。[サービス中継の改訂案](service-relay.md) §6.10〜11 と本書 §7.3.1〜2 は同じ判定規則を示す。正本は中継案 §6.10〜11 で、本書の §7.3.1〜2 はその写し (提案)。

- **Nexus**　提供側の実装参照は公開版では省略。対向試験の対象版は要確認。

- **Actio** `c9634beaa669`　[spec/feature/task-list-api.md](https://github.com/LUDIARS/Actio/blob/c9634beaa669f0dbeac43f1c0c7d9632c201a414/spec/feature/task-list-api.md)、[src/db/task-list-page-repository.ts](https://github.com/LUDIARS/Actio/blob/c9634beaa669f0dbeac43f1c0c7d9632c201a414/src/db/task-list-page-repository.ts)、[spec/feature/task-integration/spec.md](https://github.com/LUDIARS/Actio/blob/c9634beaa669f0dbeac43f1c0c7d9632c201a414/spec/feature/task-integration/spec.md)、[excubitor.catalog.yaml](https://github.com/LUDIARS/Actio/blob/c9634beaa669f0dbeac43f1c0c7d9632c201a414/excubitor.catalog.yaml)

- **Lictor** `d5495250bc63`　[spec/interface/concordia-client.md](https://github.com/LUDIARS/Lictor/blob/d5495250bc6371aa55abc185ba4c68669a2636b2/spec/interface/concordia-client.md)、[spec/feature/session-collaboration.md](https://github.com/LUDIARS/Lictor/blob/d5495250bc6371aa55abc185ba4c68669a2636b2/spec/feature/session-collaboration.md)、[src/concordia.ts](https://github.com/LUDIARS/Lictor/blob/d5495250bc6371aa55abc185ba4c68669a2636b2/src/concordia.ts)、[excubitor.catalog.yaml](https://github.com/LUDIARS/Lictor/blob/d5495250bc6371aa55abc185ba4c68669a2636b2/excubitor.catalog.yaml)

- **Excubitor** `efcba3ef3e82`　[catalog/FRAGMENTS.md](https://github.com/LUDIARS/Excubitor/blob/efcba3ef3e82c1a0675a7a5e3f5912150686715e/catalog/FRAGMENTS.md)、[src/catalog/loader.ts](https://github.com/LUDIARS/Excubitor/blob/efcba3ef3e82c1a0675a7a5e3f5912150686715e/src/catalog/loader.ts)、[excubitor.catalog.yaml](https://github.com/LUDIARS/Excubitor/blob/efcba3ef3e82c1a0675a7a5e3f5912150686715e/excubitor.catalog.yaml)

- **Conflux** `9f8042931fbe`　[spec/architecture/cc-integration.md](https://github.com/LUDIARS/Conflux/blob/9f8042931fbe75ed96b2cf4df227fad3028244c8/spec/architecture/cc-integration.md)、[spec/feature/playable-results.md](https://github.com/LUDIARS/Conflux/blob/9f8042931fbe75ed96b2cf4df227fad3028244c8/spec/feature/playable-results.md)、[src/playable-results/domain/build-events.cpp](https://github.com/LUDIARS/Conflux/blob/9f8042931fbe75ed96b2cf4df227fad3028244c8/src/playable-results/domain/build-events.cpp)、[src/playable-results/domain/model.hpp](https://github.com/LUDIARS/Conflux/blob/9f8042931fbe75ed96b2cf4df227fad3028244c8/src/playable-results/domain/model.hpp)、[excubitor.catalog.yaml](https://github.com/LUDIARS/Conflux/blob/9f8042931fbe75ed96b2cf4df227fad3028244c8/excubitor.catalog.yaml)

- **Cernere** `d5ad12300087`　[spec/feature/service-token.md](https://github.com/LUDIARS/Cernere/blob/d5ad12300087a1fb24f0947b40b0f3b78ef69250/spec/feature/service-token.md)、[excubitor.catalog.yaml](https://github.com/LUDIARS/Cernere/blob/d5ad12300087a1fb24f0947b40b0f3b78ef69250/excubitor.catalog.yaml)

- **Revisor** `5def65e30737`　[spec/feature/local-workspace.md](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/spec/feature/local-workspace.md)、[README.md](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/README.md)、[spec/feature/review-gate.md](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/spec/feature/review-gate.md)、[spec/feature/merge-risk.md](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/spec/feature/merge-risk.md)、[spec/feature/review-completion-evidence.md](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/spec/feature/review-completion-evidence.md)、[spec/feature/remote-publication.md](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/spec/feature/remote-publication.md)、[src/local-merge.mjs](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/src/local-merge.mjs)、[src/review-gate.mjs](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/src/review-gate.mjs)、[excubitor.catalog.yaml](https://github.com/LUDIARS/Revisor/blob/5def65e3073743441fda9f944da76d86e9b571bf/excubitor.catalog.yaml)

