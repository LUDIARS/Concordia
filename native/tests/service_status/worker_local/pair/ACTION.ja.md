# 親Ccの登録済み処理API　隔離契約案
UX-CC-W1 / W4 / W5。親の独立したHTTPS入口を設け、子接続や既存の管理listenerに公開ルートを混ぜない。

## 対象の確定
Concordia #29 c2a04317 native/src/session_runs/catalog.cpp 105–110 と ledger.cpp 607以降の検証済みTargetForm.idを参照する。URLでは小文字英数字とハイフンの1〜64文字に限定。人名、Cr主体、workerの自己申告IDを使わない。再登録時は対象世代と承認を更新する。現行のprovider許可はclaude-cloudだけ。正式な対象とactionの対応表・配信契約が承認されるまで実運用は全拒否。
Cc 372072fc spec/feature/agent-instructions-bridge.md 43、61–65、134以降、src/agent-instructions/instruction-agent.contract.ts 1にMuse・Grokと指令受付／ACK／結果がある。外部agentの申告は本人確認にならず、Grokという依頼元と作業providerは別。#29 native/src/conflux/merge_return.cpp 139にも指令橋の制約がある。今回のmuse-statusとgrok-statusは対応表・providerともに合成で、外部送信しない。worker、Ex、Nexus側の改修なし。

## 外部契約
- POST https://cc.ai-run-do.com/{id}/{command} のみが登録を行う。commandは上記2件。query、URL符号化による別表現、自由文、任意URL・実行ファイル・資格の入力は許さない。JSONは最大256バイト、重複キー禁止、例は {"revision":1,"view":"health"} 。revisionは整数1、viewはhealthまたはsummary。命令文を連結しない。許可された版、workflow、入力、対象の世代を固定。Idempotency-Keyは小文字16進32桁で必須。組織・主体内で同じキーの同内容は同じrun、異内容は409。
- 初回202 Pending、jobId、runId、毎回別requestIdとLocation。再送は200で現状態。GET /{id}/{command}/runs/{runId} は照会だけ。未承認・本社待機、provider受付、成功・失敗を別に記録。変更にGETを使わない。自動再実行しない。外部呼出に承認入力なし。
- Cloudflare DNS/Access → CloudFront → EC2のHTTPSオリジン。Accessとorigin経路を検証してからCrの署名・issuer・audience・期限・org・sub・対象・action・HTTP操作別scopeと親ACLを毎回照合。実行直前にも失効・世代・版・承認を再検査。本社の短命grantはrunとstepごと。待機中の再認可が必要な場合は期限切れを拒否。実運用では証明済みのCloudFront経路だけが到達できる設定と、クライアント由来ヘッダの除去を必須にする。
- 隔離は専用の一時証明書でTLS相互認証した模擬ingressに限定。CF-Rayは相関補助。ヘッダー単独で権限を付与しない。ログは既知の対象とaction、時刻、認可結果、HTTP状態、requestId、jobId、runId、provider段階と検証したRayだけ。生のリクエスト、未登録文字列、本文、資格、冪等キー、エラー本文を出さない。全応答no-store。

## WSS追加境界
AIFormat 868fcbcd18db6cece9389c053a720366e575c64a protocol/service-transport.md 29、51、118–121、128–161、222–232を照合。TLS終端を伴うCloudflare・CloudFrontは外部API専用。サービス間のTLS1.3相互認証、ALPN ludiars-service/4、subprotocol ludiars-service.4 の代替には使えない。外部APIは別subprotocol cc-action-lab.4、Portusのv4物理フレームとCBORによる試験専用契約。操作番号は未割当、製品ルートは閉じる。

GET Upgradeでジョブを作らず、許可済みの明示commandだけがPOSTと同じ登録処理を通る。1接続1購読。初回snapshotと永続イベントの未ACK分、以降は変化時だけpush。端末はrunIdとeventSeqで重複排除し連続分をACK。再接続は同じ主体と登録scopeを再確認。16bit requestIdは接続内の照合に限定し、CcのrequestIdとは分離。セッションIDとRayはhandshake時に固定。各フレームで認証再検査。キュー上限・サイズ制限と切断復旧を検査。WebSocket Ping/Pongはアプリイベントに含めない。
