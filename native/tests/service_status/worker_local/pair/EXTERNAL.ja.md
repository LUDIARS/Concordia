# 外部API購読とTLS境界

## 接続者向け仕様
[別紙](ACTION.ja.md)のPOSTと同一の対象・action・冪等キーを使う。試験用targetはdesk-1。登録済み対象に対する管理側の明示許可が前提。試験用HTTPSは一時証明書による相互TLSでloopbackに待受しHostをcc.ai-run-do.comとした。実DNSを使っていない。親Ccの同じSQLite接続を使う別アプリで、製品listenerへの登録はない。

| 入力 | 応答と責任 |
|---|---|
| POST /{id}/{command} | 202 Pending、jobId、runId、Location。冪等な再試行は200、同じキーで異なる入力は409。許可主体とorgで分離 |
| GET /{id}/{command}/runs/{runId} | 読取scopeに限定。状態とeventSeq、ETag。変更なしは304。切断時は既存の適応型短周期照会の対象にする。長ポーリング・SSEなし |
| WSS GET Upgrade /{id}/{command} | 実行なし。非ブラウザーの許可済みクライアントのみ、Origin付き拒否。Cr試験証票の署名・aud=cc-action・sub・org・target・route・scope・期限・失効・consumerを検査。毎フレームと待機中に資格とACLを再確認。不一致なら切断し新資格で再接続 |
| COMMAND | submit専用。CBOR mapのkeyとbodyをPOSTと共通処理。最初のresponseにsnapshot、状態とID、購読者の累積ACK。購読は1接続1run |
| SUBSCRIBE | read専用。runIdを認可してsnapshot、その後に未ACK分を昇順replay。snapshotのeventSeqは最新位置。古いreplayで表示を巻き戻さず連続受信を確認 |
| ACK | runId、eventSeqを指定。runと認証済みconsumer単位で累積保存。送信済み上限を越える番号は拒否。未ACK最大3件で送信停止、4KiB上限、送信期限2秒、接続内要求番号再利用禁止、最大128要求。ハートビートは別 |
| 状態 | Pending → DecisionWait → Authorizing → HQHold → Authorizing → Running → ProviderAccepted → Succeeded。別runでFailedとUnknownからの照会復旧も検査。Unknownを自動再実行しない。実provider操作はない |

### バイナリ検証の範囲
[AIFormat固定仕様](https://github.com/LUDIARS/AIFormat/blob/868fcbcd18db6cece9389c053a720366e575c64a/protocol/service-transport.md) 29、51、118–121、128–161、222–232。Celeritas 551d539022b5783d11239744d60579f4b523e96d の src/remote/web_socket_route.cpp が参照する [Portus](https://github.com/LUDIARS/Portus/blob/32659970a4f9f148aab6de10033bbf2ea40adcc7/cpp/src/chain/service_frame.cpp) と Lorica bf6e494bb709b9c567e1f73c40968e35553dffe1 の固定ソースを未改変でC++23ビルド。WSS binaryメッセージに物理フレーム1件、無圧縮、var15長・kind・16bit BE番号・body・CRC8。request=1、response=2、push=6。pendingはEND_STREAMなし、終端pushで付与。接続内番号とCcのrequestId、永続runIdを分離した。

外部試験用subprotocol cc-action-lab.4のみ。アプリ操作番号65001〜65003と版1はローカル試験専用。固定8バイト要求ヘッダの認証長は双方0で、資格はhandshakeで検査。実SFPCの操作番号・serviceAuth・subjectAuth、ALPN、標準エラー・分割やGOAWAYは未検収。Cloudflare/CloudFrontでTLS終端する入口は正式サービス間SFPC経路にできない。正式化時は外部APIのアダプターと、別の認証済み内部経路を分ける。

## Cloudflareの検収を分ける
[公式ヘッダー](https://developers.cloudflare.com/fundamentals/reference/http-headers/) と [Logpush](https://developers.cloudflare.com/logs/logpush/) を参照。Cf-Rayは手掛かりで、認証や一意な業務IDとして扱わない。[HTTP Requests](https://developers.cloudflare.com/logs/logpush/logpush-job/datasets/zone/http_requests/) のRayIDとCcのRay本体を時刻・対象と合わせ、[Access Requests](https://developers.cloudflare.com/logs/logpush/logpush-job/datasets/account/access_requests/) のRayIDは該当記録がある時だけ照合。WebSocketの個々のメッセージはCc側の記録で追跡。Cloudflare側に全フレームログがあるとは扱わない。

Logpushの利用可否はデータセット別。公式資料上、Access RequestsはZero Trust Pay-as-you-goまたはZero Trust Enterprise。他製品のEnterprise契約だけでは保証されない。対象zoneとアカウントの読取口、既存job、ログ保存先の受信記録を確認できず、契約・費用・実配送は未確認。旧cc-playtest用経路を流用しない。正式検収は既存認可済みの設定で対象ホストのAccess保護とCloudFront直達防止を確認し、必要なRayID・時刻・状態・ホストだけを照合する。クエリ、ヘッダー全体、本文、秘密を出力しない。実ログが配送先で読めるまで完了にしない。
