# ワークフローの分類・個別起動・照会 v1（設計草案）

ここに書くのは端末の中だけの模擬 (画面の「見本」)。この Cc へ保存して本物のエンジンで動かす方は
[ワークフローの画面から本物の運営エンジンで動かす](ana-workflow-live.md)。

2026-12-27。基点 feat/cpp-p7i-p8 458afb37dcca1755c5cb2a4f704d21d5fddf92d1。
編集・合成履歴は [ana-cc §5.5](ana-cc.md) で先に定義した。追加の名前空間は設計先行の追加指示が
届いた時点で ID・表示・絞り込みの一部に着手済み。ここで残りの実装前に境界を固定する。
UX-CC-W2/W4/W5、CC-INV-02/03/04/06/07、U12/U16。所有は ana-engine の surface。

## 分類と同一性

- グループ名 / ワークフロー名は表示と検索に使う。どちらの一覧でも両方で絞り込める。
  グループから起動しない。役割・権限・tenant・project は名前から推定しない。
- 安定キーは flow（下書きの uid）、版は rev。新規と文章案は独立 ID。保存済みを読み込んだ編集は
  ID を維持して追記保存。別グループの同名は可。同一の組は NFKC・前後空白除去・小文字化後に
  別 ID へ重複割当しない。旧名も予約する。実行開始時の名前と版は固定し、後日の改名は遡及しない。
- 端末保存は同じ origin 内の Web Locks と未使用キーに限定。保存拒否・競合時は上書きせず編集を残す。
  保存済みの選択・ファイル読込・検査には起動の副作用がない。

## 一件限定の起動要求

既存の surface/routes.cpp Operator::start、engine/engine.cpp Engine::start、surface/views.cpp run_view、
contract/state.cpp が正本。現基点で ANA の安全な MCP 起動契約は確認できない。新しい RPC やサービスを追加しない。
MCP 担当への境界は以下の request と結果の run.id。採番・権限・起動・状態永続化は担当外。

- ワークフロー一覧で保存済みか合成サンプルの ID と版を一つ選び、その定義専用の JSON 例を出力できる。
  ファイルは UTF-8、最大 4 KiB、閉じたスキーマ cc.studio.start.v1。
  許容値全体を選択版から導いた JSON Schema の const に固定する。余分なキー、版・型・対象違い、
  重複キー、複数要求、任意の指示・資格・実データを許可しない。ファイルの内容はログに残さない。
  検査済みの request として合成値から再構成したものだけを扱う。
- 外枠は schema、rev、request。request だけが POST /v1/ana/runs の既存フィールド。
  project は p1、flow は選択 ID、startKey は synthetic-<flow>-<rev>、entity は receipt-1280、
  inputs は event（id 型、synthetic-1280）、title は固定の合成タイトル。
  外枠の rev は UI 側で照合し API に流さない。実接続には担当側で登録版の同一性保証が別途必要。
- 検査後に入力・版・operator 権限の確認チェックと明示的な模擬起動ボタンを分離する。
  本人承認ゲートは別に残す。同じタブで同じ開始キーなら元の run を表示し、再送しない。
  UI は実資格の照合・発行をしない。本人起動は登録済みの by.person、検証済み本人と project の operator
  が前提。#25 の原本は start.by が空のイベント専用。手動起動は実 API では許可されず、模擬の範囲に留める。

## 結果照会

POST 応答の run.id と existing に続いて GET /v1/ana/runs/{id} の run、steps、history を読む契約。
Pending は UI 表示上の非終端。ANA の running / waiting_person / blocked / paused / cancelling を含む。
完了は completed のみ。failed / cancelled / timed_out は別の終端。未確認、404、権限拒否時に再起動しない。
照会は観測のみとし、承認や合成結果の追加とは別操作にする。プロバイダー受付と実到着は別に扱う。
合成 UI では同じタブの run を読み取って模擬結果を表示し、既存 ANA のルートは隔離 C++ テストで検査する。
実 API への通信、SFPC ReadChain の新配線、運用切替、HQ 起動、外部送信は対象外。

## 追加指定の定義例（12/27 10:45 JST）

- 共通の表示索引は schema 1、uid、group、title、rev、active、access、binding。
  既存 ANA 契約の語彙と衝突させず、UI では group/title を表示し、登録の有無は binding で区別する。
  active は false に固定。端末での分類・編集は認証済みの実運用を保証しない。
- personal/receipt-total-line は安定 ID receipt-total、access は owner、binding は receipt-total。
  定義ファイルの order、links、excluded、notes と example.json の正本から flow を組み立て、
  初期版の flow が #25 と同値であることを照合する。本人限定の意図と operator の両方を模擬確認する。
  AI 判断は同じ合成例を編集した観測用の変種。独立した第三の例としては登録しない。
- foundation/revisor-test-review は同じ表示型の予約枠。binding と access は null。
  担当の承認済み定義・必要権限・入力スキーマが届くまで名称の編集・別版保存だけ許し、
  レシートの処理を流用しない。起動・処理編集・実行履歴の捏造をしない。
  3本目は指定を待つ。

## 追加指定の3本目（12/27 10:46 JST）

game-testing/ingenium-autoplay は同じ索引とファイル確認・状態照会に載せる UI fixture。
uid と binding は ingenium-autoplay、access は operator、active は false。登録ゲーム ID、版、目的は
合成の固定入力のみ。入力から自動プレイ依頼、観測と証跡、AI判断、呼出元への結果表示を順序固定する。
模擬の依頼は必ず Pending に止め、照会は進行させない。観測結果を明示的に追加し、未設定モデルの
AI判断も合成結果の明示確認を待つ。結果の型は目的への評価・良点・改善点・不確実性の4欄。
名前、要約と版を編集できる。UI fixture の処理 ID を ANA の登録済み ask として流さない。
担当から受け取る正式な定義、CLI binding、入力・結果型、権限、証跡形式の一致を確認するまで
実 CLI・モデル・ゲーム・ネットワークを呼ばない。担当側ランナーはこの UI の変更範囲外。

## 認証責任の境界（12/27 10:51 JST、U5/U12/U16）

Cernere は本人認証、権限と委譲を担う。Excubitor は環境変数とサービス起動を管理する。
Concordia は実行時、登録された操作に必要な資格だけを対象サービスに渡す。現状の再認証待ち
と DelegationVault の境界は変更しない。実委譲と各提供者での独立した承認確認は結合の前提。

- 端末下書きには実資格を入力・保存する欄を設けない。任意のキーをローカル保存から取り込まない。
  表示用の accessRequirements は #25 の subject、auth.scopes、承認の要否と不透明な合成 credentialRef
  を組み合わせる。実効性・期限は未発行とし、5分の decision 期限と資格期限を混同しない。
  提供元未登録の操作は参照・scope とも未設定。名称・ファイルから委譲を与えない。
- 参照は合成例の固定値で、実行能力はない。確認時とマクロから開く詳細で必要な権限を示し、
  実資格や環境を読まない。入力ファイル内の資格・参照指定も拒否する。
  登録先への実委譲、失効・期限・承認状態の取得、認証担当の正式な参照形式は未接続。
