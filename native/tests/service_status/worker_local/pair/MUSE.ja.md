# Muse向け接続契約案と独立検収　2026-12-30

実装はこのディレクトリの parent_transport.py、子の試験用クライアントは lab.py。製品workerと本番環境には適用しない。

## 正式配備案
各VMから許可済み親FQDNのTCP443へ外向き接続。AWS ALBのHTTPS listenerがHTTP/1.1 Upgradeを受け、非公開のCc targetへ送る。targetはALBからのみ許可し直接公開しない。子への受信規則不要。ALB既定idle 60秒を前提に30秒ごとのPing/Pongとアプリheartbeat、2回欠落で切断照合。設置時に実設定を確認する。WAFのUpgrade後フレーム検査に依存せず、親がフレーム単位で主体・失効・サイズ・型・頻度・割当世代を検査。共有DBの一意制約と世代付きleaseで多重接続を防止。ALBの振分け先が変わっても未ACKを回収。まずCc内部モジュールとして運用し独立スケールや独立再起動が必要な場合のみgateway分離。本社brokerも自ら認証済み中継へ接続する。業務資格は親が読めない経路で対象へ一時委譲。代理署名が必要なら本社内で完結させる。

## 相互試験用の固定仕様
以下は隔離JSON互換試験専用。正式ホスト名、Cr発行設定、SFPC v4の正式番号・状態通知の永続契約は未確定。JSONを製品wireとして公開しない。圧縮なし。TLSは検証必須、別originへの転送不可。

| 入口・方向 | 必須値・応答 |
|---|---|
| 端末内受取 | 許可済み親と完全一致する https://{parent}/pair#id={32桁小文字hex}&token={一回用JWT} をブラウザーで開かず解析。画面は受取ボタンのみ。試験はメモリ事前投入 |
| 子→親 POST /pair | JSONオブジェクトにidとtokenだけ。模擬Crの署名、iss、aud=parent、scope=pair、org、sub、有効期限、登録IDと発行済みtokenの一致を検査して一回消費。既定45秒。成功200でnodeオブジェクトとaccess。node内はnode、org、owner、env、cap。ownerはCrのsubから確定 |
| 子→親 GET /link | WSS Upgrade時 Authorization Bearer access。試験aud=worker、scope=connect、180秒。重複接続・異組織・失効拒否。応答は未ACKの配列。入力最大4096バイト。受信タイムアウト12秒、試験クライアントheartbeat設定4秒 |
| 親→子 配信 | seqは正整数、runIdは32桁小文字hex、idemは同一値。org、owner、node、cap、workflow、revision、hash、ref、scopeを必須。例はdemo、Cr主体、指定node、observe、fixture/status、整数1、SHA256(UTF8のfixture/status@1:observe)、fixture-reader、status.read。固定版に完全一致しない場合は拒否 |
| 子→親 WSS | JSONは {"heartbeat":true} または {"ack":"runIdの値"} または {"runId":"対象ID","status":"hold"} 。statusはpending、hold、verifiedのいずれか。verifiedは合成資格の照合。各応答は未ACK配列。カードの承認や実行完了には使わない |
| 子→親 GET /poll?cursor=N | WSS断時のみ。Nは初回0、以降永続受信済み最大seq、10進19桁以内。Authorizationは共通。If-None-Matchに前回の強いETag。即応答200配列または変更なし304空。未ACKはcursor以下でも再送。seqは全体通番のため他ノード分の飛びは許容。最大8件ずつACK後に続きを取得 |
| 子→親 POST /ack | 同じ認証と {"ack":"対象runId"}。対象一致で200 {"accepted":true}。受信永続化後に送る。同一ACKは再送可。異ノードは拒否 |
| 子→本社の論理操作 | 模擬環境のみTLS POST /grant と /consume。runId・stepId・対象・版・scope・audience・承認記録を再照合。15秒の論理発行をrun/stepで一意管理し、消費後は再発行・再起動しない。結果不明なら照合。正式版では接続資格を業務APIで使わず、本社側で用途別に認証する |

短周期照会はactive 1秒、idle 15秒を基準に失敗時2倍、基準上限60秒、±10% jitter。Retry-After秒数を下回らない。401/403・証明書異常・wire不一致は再認証待ち。WSS回復時に照会停止。Comet、長ポーリング、SSEなし。試験は有限回の遷移で、常駐スケジューラーは未実装。
