---
id: CC-ANA-REQUIRED-GATE
title: 実装候補の必須検査
domain: ana-engine
status: draft
type: feature
service: concordia
---
## 設計（実装前）

UX-CC-W1/W2/W5、CC-INV-01〜04/07/08。親は実装イベントを受理し、固定条件を照合して既存の Delegation/Revisor Delegation に一度だけ入力する。全Codex実装の完了申告と正式PR候補が対象。申告そのものは完了を意味しない。上流のワークフロー名を許可条件にしない。既存4定義のどれが実装を生んでも同じ規則で、実装を生まない通常操作は対象外。検査結果・判断から実装イベントを再発行しない。

### 入力・権限

登録済みの組織・プロジェクト・作成主体で認証した供給元が、候補ID、単調増加する通知番号、登録repo、head、base、実装manifestを通知する。manifestは版、変更項目ID、変更前後の内容hashを持つ。一意なID順の完全な組から再計算し、一致しない場合、無変更、同一通知番号で異なる内容、旧通知、別の型・版を拒否。起動キーは承認済みの実行版、候補範囲、固定入力と検査方針を含め、通知種別を含めない。再通知で既存runを照会し、head/base/manifest/検査版が変われば前の判定を無効化して別のrunを取る。旧結果で新しい候補を完了させない。

### 処理の境界

- 既存シートと別に必須ゲートのデータを定義する。検査の名簿、役割、実行先、証跡要件は信頼する側の設定。設定ファイルの読込で起動しない。隔離ホストの明示的な試験通知だけが、operator、登録済み定義の内容、UID、active版、digest を照合し、既存の runs の入口を使用する。
- Revisorは明示的なサービス境界。読取専用の既存 RevisorProvider に書込権限を足さない。実提出・LLMは未接続。LLMが必要な検査は許可された子とNexusから固定証跡を受けるまで未実行。親に推論機能を置かない。重量検査は別の適格ワーカー。
- 個別の実行状態、理由、証跡、予測スコアと尺度・算出版、担当、対象版、再検査理由を管制ビューへ。検査が未実行・失敗・証跡不足なら後続不可。試験PASS、実装完了、正式な検収、マージを独立に扱い、試験だけで正式検収・マージを許可しない。通知番号・候補・判定は運営の台帳に残る (下の「再起動をまたぐ記録」)。再起動時の配信と外部権限は未結合。

## 検査方針と試験入口

- `native/tests/ana/fixtures/gates/implementation.json` がデータ正本。既存シートの正式名、固定版の入力対応と証跡を受け取る状態、必要な検査名・能力・実行先を宣言する。workflows/required_gate.hpp は通知の固定化と必要証跡の照合を行う。過去の4定義と各ノードは変更しない。
- 呼出元は通知番号を単調増加させ、同一実装の完成とPR候補で同じ repo・candidate を使う。manifest は version 1、changes、digest。変更は不透明な id 昇順で、before と after は SHA-256 小文字、追加前・削除後は null。変化のない項目は含めない。digest は空白を含まない UTF-8 JSON の `[1,[[id,before,after],...]]` の SHA-256。実ファイル名、本文、トークンは渡さない。値の真正性は供給元で保証し、親が勝手にリポジトリへ接続しない。
- シートは既存の `workflows/check` と保存、有効化を経る。表示名で検索後、対象 project と UID、active 版の固定内容を Book::compile し、登録 digest と照合する。改変・停止した版には起動要求を出さない。同一の通知を受けてもテストは一度だけ。履歴の旧版は最新判断の対象から外す。現在の版が変わったら、以前に同じSHAがあっても新しいrunで判定する。
- 試験専用の `POST /v1/ana/test-implementation-events` は合成の同一オリジン・管理者確認が必要。既存の人による開始を無人イベント起動へ変更していない。台帳の操作は従来の `POST /v1/ana/runs` と同じ認可・入力検査・冪等性を使用する。実 Codex の完了フック、正式なGitHub送信、リアルタイムのRevisor結果受信は未接続。試験外ではこの入口と合成の提供者をビルドしない。
- 固定観測 `fixtures/gates/service-records.json` は必ず repo・head・base・manifest を照合してから使う。通知から score・PASS・実行先・費用の上書きはできない。成功と表示するには必須全件に対し、対応する実行先と能力、固定条件、成功、完了率100、読取り可能な証跡が必要。管制ビューの「試験 PASS」はその上で実台帳が証跡確認まで進んだ場合にのみ表示する。試験用の証跡は合成値であり署名や本物の成果物の証明ではない。
- 試験の手順は ana-parent-sheets.md のビルドと同じ。以下の H は同じ隔離テストホスト、B は検収出力先。実行ごとに新しい出力先を使う。

```sh
ctest --test-dir "$B" -R 'required_gate|workflow_gates'
python3 native/tests/ana/required_gate_ui.py "$H" "$B/gate-shots"
python3 native/tests/ana/program_boundaries.py "$H"
python3 native/tests/ana/worker_boundaries.py "$H"
python3 native/tests/ana/control_board.py "$H" "$B/gate-shots"
```

## 再起動をまたぐ記録

`workflows/gates.*` (`Gates`) が、運営の台帳 (`LedgerStore`) に残す。新しい保存先は作らない。

|残す物|記録の種類|中身|
|---|---|---|
|今の候補|`gate-candidate` (候補ごとに 1 つ)|今の回の番号|
|検査の 1 回|`gate-attempt`|固定した head・base・変更の一覧・決まり・動かす版、最後に受けた通知番号と種類、前の回から変わった物、前の回の run、始めた run、最後の判定とその元|
|判定|`gate-verdict` (追記だけ)|状態、結果のダイジェスト、時刻|
|出来事|履歴 `gate.accepted`・`gate.noticed`・`gate.started`・`gate.judged`|だれが、いつ、どの回|

- **受ける (`accept`)・始める (`start`)・判定する (`judge`) を別々に残す。** どこで落ちても、まだの物は「まだ」と残る。同じ通知を受け直せば続きから進み、検査の起動は 1 回だけ (起動の鍵を回の番号から決める)。
- 番号が今より小さい通知と、同じ番号で中身の違う通知は `stale`。起動し直した後も同じ。
- 候補・決まり・動かす版のどれかが変われば新しい回にする。前の回の判定は残すが、もう書き足せない (`superseded`)。元の候補へ戻しても、前の合格は使わない。
- 今の候補を通してよいかは `held` に聞く。今の候補・今の決まり・今の動かす版で合格し、run が証跡の確認まで進んだときだけ空を返す。合格は、正式な検収でもマージの許可でもない。決まりのファイルに許可と書いても、起動しない。
- 決まりと、検査に使うワークフローの中身は、設定 `workflows.gates` (`{project, policy, sheet}`) が持つ。登録した動かす版の中身がこれと違えば、通知を受けない。
- 読む口は `GET /v1/ana/workflows/gates` (operator の役割のある人だけ)。まだ始めていなければ `run` が、判定していなければ `report` が無い。通知を受ける口は `POST /v1/ana/workflows/gates` (`{project, event}`) で、本人と確かめた operator だけが、出所を確かめた通知を渡せる。受けただけでは始めず、始めるのは `POST /v1/ana/workflows/gates/:attempt/start` (`{facts}`) の別の操作で、もう始めていれば同じ run を返す (人のいない起動は開いていない)。

本番適用には信頼された実装通知の出所と差分の照合、実Revisorの受付IDと結果の照会、署名・取消・権限失効時の照合、正式な受理判定との連結が必要。実運用の全実装について検査済みとは扱わない。
