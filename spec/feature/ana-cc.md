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

AIFormat で未採番の操作番号・エラー番号・ALPN・port はコードに書かない。設定で渡されるまで新しい通信は開かない (`wire/`)。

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
