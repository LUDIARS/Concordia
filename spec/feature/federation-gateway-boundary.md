---
type: feature
title: 複数拠点 Gateway の現状確認とプロセス分離案
service: concordia
domain: federation
status: draft
updated: 2027-01-02
---

# 複数拠点 Gateway の現状確認とプロセス分離案

- Actio `actio:f77daabd-bff8-4ef5-89bc-050e4f5c0014`
- 対象版 `4c2b8bff0`。既存の `federation` と `chat-platforms` の境界を使用する。
- 価値とシナリオは UX-CC-W1 / UX-CC-S1（操作先の拠点を取り違えない）、UX-CC-W5 / UX-CC-S3（中断の範囲を見分け、復旧後に継続する）。不変条件は CC-INV-02（認可）、CC-INV-03（重複防止と結果照合）、CC-INV-07（所有権喪失後の停止）。[プロダクト UX](../ux/product.md) · [DDD 実装方針](../architecture/ddd.md)

## 現行構成

| 観点 | 実装済みの範囲 | 未実装・未検証の範囲 |
|---|---|---|
| プロセス | 本社 Cc が連合 listener を別ポートの WS 専用面で起動し、拠点 Cc がそこへ接続する。埋め込み Discord Bot と listener の ingress・egress・ミラーは同じ本社 Cc 内で関数を注入してつなぐ。`DiscordGatewayPool` はプロセス内で同一トークンの Client を共有する。 | 本社 Gateway を独立させ、本社 Cc と拠点 Cc の双方が接続する構成は未実装。別プロセスで動かせる `chat-worker` には現在の連合 ingress・egress・ミラーの注入がない。 [Cc の組み立て](../../src/bootstrap/core.ts) · [chat-worker](../../src/chat-worker.ts) · [Gateway pool](../../src/discord/gateway-pool.ts) · [サービス定義](../../excubitor.catalog.yaml) |
| Discord セッション | Bot の論理ランタイムは guild で受信を絞る。連合ではスレッドの拠点指定や台帳、担当 guild で拠点を選び、セッションの実行は拠点 Cc が所有する。本社と拠点のフォーラムに写しを表示できる。egress は担当 guild または台帳に記録した同じ拠点・guild のスレッドに制限する。 | 拠点別の物理 Gateway やプロセス分離は現行の分離単位に含まれない。複数の実拠点での同時ルーティング、相互の誤配達の有無は今回未検証。 [Bot](../../src/discord/bot.ts) · [連合 runtime](../../src/federation/runtime.ts) · [担当 guild の認可](../../src/federation/department-routing.ts) · [ミラー](../../src/federation/hq-session-mirror.ts) |
| 認証と通信路 | listener は `hello` の `site_id` とトークンを登録簿に照合し、失効済みの拠点を拒否する。トークンは SecretBox で暗号化して保存する。`ws://` は loopback または tailnet IP リテラルに限り、拠点間の暗号化は WireGuard、tailnet 外は前段で終端する `wss://` に依存する。listener の接続元制限と URL 保存時の検査は CC-FED-T1/T2/T3 に従う。 | Gateway と本社 Cc の間の認証・通信路は未実装。現行の実機での待受アドレス、tailnet ACL、TLS 終端、トークン失効後の接続状態は今回未検証。共通プロキシでは TCP 接続元単位の認証制限を複数拠点で共有し得る。 [信頼境界](federation-link.md#信頼境界-phase-0) · [登録簿](../../src/db/federation-sites-repo.ts) · [通信路ポリシー](../../src/federation/transport-policy.ts) |
| 障害と再接続 | 拠点のリンク断では、本社 listener が受理したイベントを拠点別の SQLite outbox に保持し、再接続後に未 ack 分を再送する。拠点は ack 前に inbox へ永続化し、処理失敗・再起動でも再処理する (処理済みの再送は ack のみ)。拠点から本社への egress / mirror-open は送信前に拠点 outbox へ永続化し、再接続後に同じ request_id で再送する。本社は受領台帳で同じ依頼を 1 回だけ実行し、再送には保存した結果を返す。実行中に落ちた依頼は再実行せず結果不明として返す。拠点側は本社からの無応答を検知し、1 秒から最大 60 秒まで倍増する間隔で再接続を試みる。`revoked` / `auth_failed` では再試行を止める。 | 本社 Cc が停止すれば、本社の埋め込み Gateway と連合 listener を通る経路が止まる。未受理の Discord イベントはどの台帳にも入らない (Gateway 独立化が残る)。inquiry / proposal 系フレームは保全対象外。実環境での切断、復旧時間、再送結果は未検証。 [本社 listener](../../src/federation/hq-listener.ts) · [拠点 client](../../src/federation/site-client.ts) · [outbox](../../src/db/federation-outbox-repo.ts) · [保全台帳](../../src/db/federation-preservation-repo.ts) |

## 検証記録の照合

- [連合リンクの既存テスト](../../tests/federation-link.test.ts) は、認証、誤トークン・失効拒否、切断中に蓄積したイベントの順序付き配送と ack、未送信 seq の保護、終了時の接続処理を対象にする。実機でのネットワーク復旧は別途検証が必要。
- [通信路ポリシーの既存テスト](../../src/federation/transport-policy.test.ts)、[拠点ルーティングの既存テスト](../../src/federation/forum-site-routing.test.ts)、[フォーラム連携の既存テスト](../../src/federation/remote-session-site-parity.test.ts)、[Gateway pool の既存テスト](../../src/discord/gateway-pool.test.ts) は各境界の確認に再利用できる。今回はテストの定義を参照した。
- 2026-10-06 の [tailnet 設定タスク](../tasks/2026-10-06-federation-tailnet-site-provision.md) は複数拠点の online 確認を完了条件に挙げている。対象版の同記録に接続確認結果は記載されていない。2026-10-13 の [egress メンション検証記録](../tasks/2026-10-13-federation-egress-mention.md) は本社台帳由来のメンションだけを使う回帰検証の結果を記録している。

## 独立 Gateway の設計案

Gateway プロセスが Discord 接続とその再開を所有する。本社 Cc は拠点登録・担当範囲・本社側スレッド対応を、各拠点 Cc は自身のセッション実行とローカル状態を所有する。Gateway は認証した接続の拠点と配送先を照合する。既存のプロトコル、拠点登録簿、ルーティング、スレッド台帳、outbox を再利用候補とし、プロセス内の関数注入をプロセス間の境界へ置き換える設計を検討する。Gateway を経由する既存連合クライアントの互換性、永続キューの書き込み所有者、段階移行時の切り戻しは実装前に確定する。

切り替え時は Bot トークンの接続所有者を一つに保つ。切り戻す場合は独立 Gateway の配送と Discord 接続を停止したことを確認し、未完了の配送 ID と結果を保存してから埋め込み経路を復帰させる。共有 Gateway 自体の停止は全拠点の共有 Discord 経路に影響する。

### 将来の受け入れ条件

以下のシンボルは設計上の確認対象。確認時は本社と二つ以上の拠点を使い、対象版、プロセス ID、拠点、配送 ID、結果、復旧時刻を秘密値なしで記録する。

C-1 connectGateway(client): 本社 Cc と各拠点 Cc が独立した Gateway プロセスへ接続でき、同一 Bot トークンの Discord 接続所有者が切り替え時も一つに保たれる。

C-2 routeSession(event): 本社・拠点 A・拠点 B で同時に起動・返信しても、それぞれの所有拠点でのみ処理され、対応する写しだけに反映される。別拠点の宛先への操作は拒否される。

C-3 authenticateGatewayLink(connection): 本社・拠点を認証し、未登録・不一致・失効済みの資格情報と許容外の平文経路を拒否する。拠点間では承認済みの暗号化経路だけを用い、資格情報をログへ出さない。

C-4 recoverGatewayDelivery(delivery): 拠点一つの切断、本社 Cc 停止、Gateway 停止を別々に確認し、継続できる経路と失われた範囲を記録する。再接続後に未 ack 分を照合し、応答を失った副作用を確認なしで再実行しない。未受理・期限切れ・破棄は復旧済み件数に含めない。
