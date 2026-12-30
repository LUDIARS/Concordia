---
title: ANA-Cc (運営エンジン) の実装の決めごと
type: feature
id: CC-ANA
service: concordia
domain: ana-engine
status: draft
---

# ANA-Cc (運営エンジン) の実装の決めごと

設計は [review/ana-cc-neon-20261223](https://github.com/LUDIARS/Concordia/pull/12) の一式
(`spec/design/ana-cc-neon-review/`)。この文書は、その設計を C++ 版 (`native/src/ana/`) に載せるときに決めたことだけを書く。
設計が未決としていた点は「選んだもの」と「変えるときに触る所」を並べる。LLM が書いた draft で、利用者の言葉は §1 だけ。

## 1. 利用者が決めたこと (2026-12-24)

- 「C++23 は自分の指示」「C++で統一」「TS撤廃」「CcいまC++になってるはずなのでそのうえで実装ね」

土台は C++ 版 (`feat/cpp-p7i-p8`)。Node 版には何も足さない。Node 版の削除・本番の切り替え・データ移行はこの実装に含めない。

## 2. 未決への答え

| 設計の番号 | 選んだもの | 理由 | 変えるとき |
|---|---|---|---|
| U1 / 未決 1 基点 | C++ 版を C++23 にして使う | §1 | — |
| U2 / 未決 2 保存先 | 永続化の口 (`ledger/store.hpp`) を先に切り、C++ 版が今使っている SQLite を暫定のアダプタにする | Horreum はまだ無い。D18 (保存先は Ho 経由の KVS か PostgreSQL) へは口の実装を足して移す | Horreum の名前付きの束で口の契約試験 (`ledger_test`) が通ったら差し替える。SQLite を正本として残さない |
| U3 / 未決 3 run の正本 | ワークフローの run は Cc。走行 (エージェントの起動・終わり方・使用量) は Nexus | D9・D11・D14。別の ID に分け、食い違えば「不明」と出して人に渡す | 走行の写しは `connect/` だけが持つ |
| U4 / 未決 4 | 狭めた案のまま (新しい通信に資格の省略なし、blocked から人が事実を上書きしない) | 狭い側は後で広げられる | — |
| U5 (C4) 承認と Cernere の断 | 承認の記録は台帳に残り、本人の再認証の後に同じ承認で一度だけ送る | 設計の提案 C4 | `Policy::approval_survives_disconnect` を false にすると、再認証に加えて承認を取り直す |
| U6 (C8) 出版の確定 | Cc の上限付きの読み直しと、人の再照合 | Revisor の側の追加を待たない | 知らせが来たら `ReportEvent` で受けるだけで足りる |
| U7 (C9) 並列 | 逐次だけ | 設計の推奨 | — |
| U8 (C10) tenant | 1 つの固定値 (`CONCORDIA_ANA_TENANT`) を全部の識別子に入れる | 型には残し、後で Cernere の組織に替えられる | 設定の値と、既存の行の移行 |
| U9 人の権限によるマージ | 対象外。Revisor の自動マージだけを追う | 既存の口の承認は審査版に束縛されていない | 判断カードを付けた主題として足す |
| U10 セッション終了時の自動提出 | 止めない。work は搬送受領証と突き合わせて合わない PR を採用しない | 他ドメインの状態を変えない | — |
| U11 セッション由来の依頼 | 受けない | 主体の型が無い | — |
| U12 (C6) 通知と承認 | 通知は Web の回答への誘導だけ。承認できるのは Cernere で本人と分かる人。ソロは管理トークンを示した持ち主 | 依頼窓口 (決定 44) の「持ち主からの依頼」と同じ線引き | — |
| U13 照会の権限 | 本人の操作で出した kick は、本人の委譲があるときだけ照会する | 設計の「決まるまでの扱い」 | `Policy::query_needs_subject` |
| U14 終端の知らせ | 知らせだけでは進めず、GetResult で確かめてから進める | 同上 | `Policy::terminal_event_suffices` |
| U15 後継 run | 前の run が確定した登録は出し直さず、読取で確かめる | 同上 | — |
| U16 承認の独立検証 | 実サービスの「承認つきの書込」は有効にしない。合成の提供者でだけ通す | 検証方式が未定 | — |
| U17 新旧の切替 | C++ 版の Cc は task を自分で走らせない。1 つの task に進行中の work は 1 つだけ | 二重の書込者を作らない | — |
| U18 出版の証跡の取得元 | remote と ref は work に固定した対象から引く。Revisor が返さない値は「未確認」のまま残し、完了にしない | 推定で埋めない | — |
| 束縛項目 `effect` | 論理効果の `idem` と同じものとして扱う | 設計 (PR #12) の読み替え。利用者の答えはまだ | `ApprovalBinding` に項目を足す |

操作・エラーの番号と ALPN は、AIFormat の割り当て ([番号の割り当て](https://github.com/LUDIARS/AIFormat/blob/main/protocol/README.md)・[サービス共通操作契約](https://github.com/LUDIARS/AIFormat/blob/main/protocol/service-operations.md)) をコードに持つ (`wire/registry.cpp`)。設定では変えられない。port はサービスごとに PORT-MAP から、フレームの上限は合意が無いので、どちらも設定で渡す。書かなければ起動しない。

### 2.1 受入試験で決めた線引き

設計だけを根拠に書いた受入試験 (`native/tests/ana/acceptance_*`) が見つけた穴を塞ぐために、フロー定義と再開の条件に足したもの。

- **読んだ版の照合 (`expect`)**: 型が合うだけの読取で別の版を「確かめた」ことにしない。完了条件に使う読取の結論が commit・hash・成果物を返すなら、照合する値を書かないフローは始められない。違えば `mismatch` で人に渡す。
- **公開の対象 (`publication` の change・head・pr)**: 証跡どうしが揃っていても、この run が出した変更のものでなければ完了にしない。
- **条件の版**: 満たした条件に、仕事を頼んだときのタスクの対象版を残す。頼んだ後に条件が変わったら、古い証跡では完了にしない。
- **送る直前の見直し**: 許可した人の役割と、始めた人の `operator` も見る。許可した人が役割を失っていれば聞き直し、始めた人が失っていれば止める。
- **前提**: タスクに前提があれば、始める人が確かめたと示すまで始めない (`preconditionsConfirmed`)。Cc に前提を確かめる口は無い。
- **食い違い (`conflict`)**: 取消でも閉じない。提供者が先の結果を認めたときだけ、人の確かめ直しで解ける。
- **取消と公開**: この run が出した変更の公開が決まるまで、取消で閉じない。公開が済んでいれば、完了まで見届ける。
- **後継 run**: 宣言の説明だけが変わっても、同じ機能の同じ版に同じ引数で確定した書込は出し直さない。

## 3. 部位と依存の向き

```text
surface (HTTP・カード・画面・計測)   connect (Actio・Genius・Nexus)   evidence (Revisor・remote の実測)
                     \                      |                       /
                      +-------------- engine (use case) ----------+
                                            |
                       ledger (永続化の口と SQLite)   services (登録簿・許可・提供者の口・トレース)   wire (フレーム・TLS)
                                            \               |               /
                                                 contract (型・遷移・検査。I/O なし)
```

- `contract/` は I/O を持たない。状態の遷移表 (`state.hpp`) はここ 1 か所だけにある。
- `engine/` は `ledger` と `services` の口だけに依存し、特定のサービスの名前・主題を書かない (CC-RELAY-INV-18)。
- 外への呼び出しは取引の外で行い、前後の取引で条件付きに確定する。

## 4. 契約の版

`kContractVersion` (`contract/primitives.hpp`) を上げるのは、型・状態・遷移・識別子の意味が変わったとき。上げた PR では `native/tests/ana/` の全部を回し直す。
契約例の fixture は `native/tests/ana/fixtures/`、独立の受入の入力は `native/tests/ana/acceptance/` に分ける。

## 5. 組み込みと設定

`surface/` が Cc に組み込む。環境変数は [native/README.md](../../native/README.md) の表、設定の形は `native/src/ana/surface/config.hpp`。

### 5.1 開き方と閉じ方

- 既定は閉じている。`CONCORDIA_ANA=1` のときだけ組み立て、`/ana` と `/v1/ana` の要求だけを受ける。切なら、Cc の応答は 1 つも変わらない。
- 台帳は Cc 本体の DB と別のファイル (U2)。担当になるのは待ち受けを始められた後なので、同じ port で起動に失敗した 2 つ目の Cc は、動いている Cc の担当を奪わない。
- 設定が読めない・知らないキーがあるときは、理由と場所を出して起動しない。秘密の値は書けない。
- 停止は、受け口 → 通信 → 進める糸 → カードの順。提供者に頼んだ途中なら、それが戻るのを待つ。止まった所は次の起動で照会から続ける。

### 5.2 誰が何をできるか

| 要求 | 本人 | 読む | 操作 |
|---|---|---|---|
| 公開ホストで Cernere の SSO を通った人 (`publicHost: true`) | その利用者 ID | できる | 役割があれば。同じオリジンの画面からだけ |
| ソロで管理トークンを示した要求 | 持ち主 (`CONCORDIA_OWNER_CR_USER_ID`) | できる | 役割があれば |
| 組織で管理トークンだけの要求 | 確かめられない | できる | できない (403) |
| 公開側でない、そのほかの要求 | 確かめられない | できる | できない (403) |
| 公開側の、上に当たらない要求 | — | できない (404) | できない (404) |

- `publicHost` の既定は false で、公開側には全部 404 を返す。組織モードで人が答えるには、true にする必要がある。
- 役割は設定にだけ書く。持ち主でも、書かれていない役割は持たない。`operator` は開始・取消・一時停止・確かめ直し・搬送受領証・条件の読み直し、判断はフローが指す役割。
- 状態を変える GET は無い。通知とカードには画面へのリンクだけがあり、答えられない (U12)。

### 5.3 まだ開かないもの

| 無いもの | 今の振る舞い | 開くとき |
|---|---|---|
| Cernere の区間ごとの本人の委譲 | 本人の操作が要る主題は、許可の後に再認証待ち (`reauth`) で止まる。何も送らない | `DelegationVault` の実装を差し替える |
| サービス間通信の資格の発行と検証 | wire の提供者へは送らず「資格を発行する口が無い」と見せる。`ReportEvent` の受け口は、鍵の合う相手でも全部断る | `WireProviderOptions::service_auth` と受け口の検証器を渡す |
| 承認の独立検証 (U16) | 承認つきの書込は、どの実サービスにも開かない。`nexus` (`agent.task.run`) は登録できるが、フローは始められない | `ProviderEntry::approved_writes` |
| エージェントへの依頼の本文の置き場 | 本文を引けないので、`nexus` はどの依頼も受けない | `AgentRunsDeps::brief` |
| 定期・イベントでの開始 | HTTP からの開始は人だけ | 起動の元を決めて `Engine::start` に渡す |

### 5.4 カード・画面・計測

- `ana-decision` は開いている判断 (鍵は判断の ID。版が変わっても 1 枚)、`ana-attention` は停止・再認証・公開待ち・滞留の run (鍵は run の ID)。入力の値・ID・提供者の文は載せない。人が破棄したカードは開き直さないが、判断は画面に残る。
- 滞留は、工程に入ってからフローの `stalledAfterMs` を過ぎても進行中か取消の確認中のもの。失敗とは数えない。
- 画面は、証跡が揃うまで終わりの工程の文を出さない。取消・失敗・期限切れ・不明は、別の言葉と印で出す。
- 計測 (`GET /v1/ana/metrics?sinceHours=`、既定 168、最長 2160) は台帳の履歴だけから作る。成功・失敗・取消・期限切れは別の数で、完了率は出さない。人の待ち時間は判断の版が開いてから許可か拒否まで、処理の時間は送ってから結果の確定まで。測れないものは `unmeasured` に名前だけを出す (`tokens`・`cost`)。

### 5.5 草案 • 運営からワークフローを組み、止まった場所を読む（UX-CC-W2/W4/W5）

[分類・個別起動・照会の境界](ana-workflow-studio.md)

`/ana/workflows` は ana-engine の surface 内の隔離試作。運営と同じ公開境界・カード・状態記号を使う。
所有者はこのブラウザー。版付き下書きから全体列と選択カードを描き、本人が確認した版を端末に別名保存する。
読み込みや文からの案は新しい作業コピーにする。合成実行ごとにその時点の定義と履歴を保持し、ページ終了で破棄。
運営の登録・台帳・承認・外部作用を変更しない（CC-INV-02/03/04/06/07、U12/U16）。公開・起動の入口は設けない。

- 入力例は合成 1,280 円のみ。#25 の c3c803a6fbceb6fd2dfdf0662e03ba587c3f9120 の
  native/tests/ana/fixtures/skills から qs/cc/conexus と receipt-total-flow を固定して参照。
  manifest の版・効果・宣言ハッシュを参照し、編集後の digest や権限を発行しない。
  先行する成功出力の名前と型を検査し、条件の除外は終端へ。並列化しない。承認は送信 state の decision と不可分。
- 現行の登録済みフロー閲覧・判断回答の口には文から作成する契約がない。文は端末内の例選択にのみ使う。
  AI 判断はカタログに実モデルの宣言がないため未設定。合成の観測点としてのみ挿入でき、ANA の ask へ変換しない。
- 運営の run / steps / history のイベント表示に合わせ、同一実行内だけで順序を付ける。
  現在の HTTP 詳細には afterSeq による差分取得がない。端末の時系列は実台帳と混ぜない。
  待機からの再開は模擬の同じ実行に追記し、失敗した外部作用を再試行しない。
  端末の保存拒否時も編集を維持する。戻すときは運営に戻り、保存済みの版を複製する。

#### 結合前の互換検査（端末内）

- 参照元は上記 #25 の合成データ。接点は `example.json` の catalogs / flow / pins。
  ブラウザーのプレビューは `{draft, flow, pins, active:false}`。draft は schema 1、rev は端末内の版。
  pins の subject ごとに version / declRev / effect を固定。非表示の認証情報や実ルートは持たない。
  提案を採用しても #25 の承認済み manifest と置き換えない。
- `concordia_ana_studio_test_host --check` は標準入力の一行で合成データを読み、
  宣言のハッシュと版、parse_flow / check_flow を検査する。実行も登録もしない。
  引数なしの試験ホストは一時 DB・ループバックの GET のみ。標準入力を閉じると停止。
- `CONCORDIA_NATIVE_TESTS=ON` で `concordia_ana_studio_test_host` を明示ビルドする。
  Chromium と Python Playwright がある環境で、リポジトリ直下から
  `python native/tests/ana/studio_ui.py <試験ホストのパス>` を実行する。
  運営の入口から型違い・承認待ち・却下・復旧・再送なしを確認する。
  この結果は別プロセスのサービス間連結、実モデル、実端末での配送を証明しない。

### 5.6 画面で作ったワークフローを動かす

[ワークフローの画面から本物の運営エンジンで動かす](ana-workflow-live.md)。既定は切で、設定の `workflows` に書いたプロジェクトだけ。

## 6. 本番で使い始める手順 (人の指示を待つ)

どれも利用者の指示があるまで行わない。Node 版の Cc には運営エンジンを足さないので、C++ 版の Cc への入れ替え (計画の P10) が先になる。

1. 役割 (`operator` と判断の役割)・公開の対象・フロー定義を書いた設定ファイルを置く。例は `native/tests/ana/fixtures/surface-config.json`。
2. `CONCORDIA_ANA=1`・`CONCORDIA_ANA_TENANT`・`CONCORDIA_ANA_DB_PATH`・`CONCORDIA_ANA_CONFIG` を起動の定義に足し、最初の 1 回だけ `CONCORDIA_DB_CREATE=1` で起動して台帳を作る。tenant は後から変えない。
3. 最初は、人の判断だけのフローと読取だけのフローを使う。`/ana` で、答える前と後・Cc を止めて起動し直した後の表示を確かめる。
4. 戻すときは `CONCORDIA_ANA` を外して起動し直す。台帳のファイルは残り、次に開いたときに続きから進む。台帳を消さない。

次のものが揃うまで、その先は開かない。

| 揃うもの | 持ち主 | 開くもの |
|---|---|---|
| 相手のサービスごとの port (PORT-MAP) と、互いの公開鍵の登録 | 各サービスの運用 | 他のサービスとの通信 |
| サービス間の資格の発行と検証、区間ごとの本人の委譲 | Cernere | 同上と、本人の操作が要る主題 |
| 公開受領証・push した SHA・統合時の base を返す口 | Revisor | 実装ワークの自動の完了判定 (今は必ず「未確認」で止まる) |
| 承認を提供者が独立に確かめる方法 (U16) | Cernere と各サービス | 承認つきの書込 |
| 名前付きの束を持つ保存の口 | Horreum | SQLite の台帳からの移行 (D18) |

## 逐次イベント連結 v1（合成受入用、draft）

対象は UX-CC-W2/W4/W5、CC-INV-02/03/04/06/07、CC-NODE-03/07、U7/U13/U16。
正本は ana-engine の既存 FlowDefinition、Catalog、ServiceRegistry、Engine と SQLite 台帳。
C++23 の connect にイベント受付の版固定、SFPC の現在状態への投影、金額の変換と制限付きの提供者ポートを置く。
実サービスの書込を許す設定、エージェントの起動、新たな HTTP 入口は追加しない。

### 定義の読み方

[native/tests/ana/fixtures/skills](../../native/tests/ana/fixtures/skills/) の
`*-manifest.json` が承認対象の固定表。構造は `manifest.schema.json` を参照。
ホストが審査済みの定義を選び、イベントから定義・権限・実行先を指定させない。
SkillDescriptor はこの表の skills と既存の各 Catalog.answers の組で読む。
service、subject、version、宣言ダイジェスト、effect、evidence に、needs、outcomes、errors、
exec（待ち・期限・保持・試行数・取消）、auth（scope・対象・承認）、lifecycle が対応する。
cost は runtimeAI=false、maxWrites は 0 または 1。AI が候補を提案した後の検査も
`compile_skills` で行う。実行は固定された宣言だけを参照する。

- `receipt-total` は確定イベント → 要約参照 → 条件 → 円表示 → 承認 → 送信依頼 → 照会。
  入力は不透明な event だけ。Qs が所有する同じ版を承認後にも照合し、私用の確定済みレシート、
  done/manual、JPY、整数 1〜9007199254740991 のときだけ使う。合計は円、補助単位は使わない。
  参照の中身はポートで一時的に扱い、preview も送信前に失われたら書き込まない。
- `build-count` は別の通知 → 件数読取 → 正整数の検査。外部書込なし。両方で同じ実行器を使う。
- 版や提供元の相違、未知フィールド、任意コマンド、循環、動的 route、型不一致、予算超過を拒否。
  固定表の差替えは人がコードと同じく審査し、動作中の run を変更しない。固定表自体は権限を発行しない。

### 入口と復旧

| 操作 | 契約 | 副作用 |
|---|---|---|
| compile_skills | ホストが別途許可したデータ種別・宛先、固定表、定義、登録簿を照合する dry-run | なし |
| execute | 認証済み tenant・project・service・actor、trigger、chain（event）、call は 1 固定 | run と受付を同一取引で記録 |
| read_chain | 同じ主体と chain、afterSeq（既定 0） | なし |

[AIFormat SFPC](https://github.com/LUDIARS/AIFormat/blob/b126866b191180ff9a7b4c0b3157fc464d0530f1/protocol/stateful-process-chain.md) の
単一の根のローカル投影。durable=true。既存の ANA 台帳の保持期間に従い、期限で再送を解禁しない。
呼出元と chain・call で受付を一意にし、主体または版の相違は conflict。別主体の照会は CHAIN_NOT_FOUND。
根は workflow。記録済み工程の結果を発生順に子とし、単位番号、after、seq を履歴から再現する。
pending のまま切断したら read_chain で差分照会する。成功は完了条件を満たした時だけ。
実サービス間の SFPC フレーム送受信、push の引継ぎ、複数 call、任意の deadline は対象外。

Conexus の POST /v1/messages は Idempotency-Key と route・operation・text だけ。
キーは tenant、project、flow と版、event、許可した route と binding 版から決める。
202 と同一キーの重複 200 は受付まで。GET /v1/messages/:id が同じ ID で sent かつ
provider_accepted のときだけ LINE 受付済みとする。端末への到着は未確認。
pending は 1 秒間隔で最大 6 回読み、超過は人に渡す。401/403/429 は Cc で再投稿しない。
provider 側の一時エラーは Conexus の同じ job で扱う。応答喪失、結果不明、照合不能は再投稿せず確認する。
取消は未送信分を止める。受諾済みの外部副作用を取り消さない。

データは device_local、user、personal-data、cache 禁止。ANA の event-chain は run の参照と
主体のハッシュだけ。run は不透明な参照、宣言版、判断と結果を保持する。金額や本文、実宛先、認証値は
汎用履歴・操作ログに残さない。テスト台帳は試験限りで、復旧には元の台帳をそのまま使う。
この枝で提供者を有効にするのは合成試験だけ。確認済みの本人認証と独立した承認検証を実サービスへ
適用できるまで、U16 の運用上の制限を保つ。

### 別プロセスでの合成受入（Linux、明示ビルドのみ）

- 通常のアプリと既存の wire の設定は変更しない。U16 のため、テストの提供者だけを登録する。
  `concordia_ana_isolated` が既存の ANA、権限判断、金額ポート、SQLite 台帳を実行し、
  Lapilli の HTTP クライアントでループバック上の Conexus に送る。合成入力は 1,280 円に限定する。
- 同一端末の両端は別プロセスの `concordia_isolated_link`。Celeritas の共有メモリ経路と TLS 1.3 の
  相互認証、起動ごとの相手の公開鍵、要求ごとのサービス・本人の試験資格を使う。外部 URL は設定しない。
  Celeritas と既存の Lapilli は Lorica の要求版が異なるため、専用の管で結び、別々にビルドする。
- SFPC の呼出しは call 1。ReadChain 0x0401・契約版 1 を使用し、Portus が要求と応答の封筒を検査する。
  受付後に結果が pending なら、一回の呼出しを終え、別の接続で状態を読む。照会時に残りの確認があれば
  合成時計を進め、GET だけを許す。push 配送の引継ぎは試験していない。
- AIFormat の Execute は Cc から提供者への操作で、Qs から Cc へイベントを渡す操作番号は未割当。
  合成受入の両端に限り、試験スロット 0x7f01（合成イベント）と 0x7f02（送信直前の再確認）を使う。
  正式プロトコルへの採番・登録は行わない。廃止済みの ReportEvent を使わない。
  本人確認の発行と承認の独立検証は実運用へ持ち込まない。証明できるのは合成主体による処理まで。
- 取消と同意失効を HTTP での受付後に遡及させない。接続断を模す試験では台帳へ結果を保存した後、
  応答を送る直前に試験用の通信部を終了する。起動し直して同じイベントを照会し、POST の増加がないことを数える。

#### 再現

Cc、Quaestor、Conexus、Celeritas、Lorica を隣り合わせに置く。
Celeritas は e59ac62f2c1635d1f325eebc95b90a10e45600d0、
その CI と同じ Lorica は bf6e494bb709b9c567e1f73c40968e35553dffe1、
Celeritas が取得する Portus は 2753196cbdb1b20716553c546e0a4fad67d35eb8。
Cc 側は従来の Lapilli と Lorica を使用する。Cc から次を実行する。

```sh
cmake -S native -B ../build -DCONCORDIA_NATIVE_TESTS=ON
cmake --build ../build --target concordia_ana_isolated concordia_ana_fixture
cmake -S native/tests/ana/isolated -B ../build-isolated -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DCELERITAS_DIR="$PWD/../Celeritas" -DCELERITAS_LORICA_DIR="$PWD/../Lorica"
cmake --build ../build-isolated --target concordia_isolated_link
```

続きは Quaestor の spec/feature/receipt-auto-intake.md「プロセス間の合成受入」を参照。
