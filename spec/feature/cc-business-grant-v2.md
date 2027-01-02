# CC-AUTH-02 / cc.business.v2 — Cr ↔ Cc ↔ Nexus（契約候補）
UX-CC-PRODUCT、web-access。初回に本人が Cr で対象・委託範囲・期限・総額・回数を確認し、パスキーで同意する。同じ本人の範囲内の通常読取・委託は反復可能。operator:identity は照会専用。既存 owner の自動変更、Sites への業務資格転送は禁止。

## 正本と形式
- 現行 /ws/project の認証済み専用 WSS。既存 module_request {type,request_id,module:"operator",action,payload}、module_response {type,request_id,payload}、既存エラー枠。以下は追加提案。旧 identity 専用チャネルの許可リストは広げない。別の認証済み業務チャネルで使用する。HTTP 新設なし。
- 厳密 JSON。全項目必須、未知・重複・空・ワイルドカード・浮動小数・型変換は拒否。各 ID は不透明な ASCII 識別子、UUID は小文字標準形、now と末尾 At は UTC 秒、カウンタは 0..2^53-1 の整数、世代・回数上限・操作・版は正。金額は単一通貨 currency (ISO 4217) の 10^-6 単位。0 は無償限定。
- consent = {consentId,revision,issuer,userId,tenantKind,tenantId,membershipRole,projectKey,recipient,actor,service,peerKey,route,scopes,dataClass,currency,maxMicros,maxUses,expiresAt}。issuer は登録済み Cr HTTPS origin と完全一致。本人 UUID、組織と役割は operator.verify の正本（personal は tenantId=userId、membershipRole=null）。recipient は単一の受信登録 ID、actor は使用主体の登録 ID。peerKey は Ct mTLS の相手公開鍵 SHA-256。route = {site,runner,provider,profile,model,project,contract}。各値は完全一致。scopes は nexus:connect、nexus:read、nexus:delegate から明示的に選んだ重複なし配列。接続だけで読取・委託不可。Cc 管理と Sites は v1 別契約。
- binding = {generation,connectionId,senderId}。受信側で発生させた接続参照を Ct の受信実体に対応させる。senderId は承認済み送信者証明の参照。Cr と受信側が実証明・利用主体・peer を検証。クライアントの自己申告は不可。
- intent = {requestId,scope,operation,version,task,run,attempt,resource,limitMicros}。requestId は同一業務で固定し wire の request_id と独立。resource は入力内容・許可の不変版。非委託の task/run/attempt は null、limitMicros は 0。版・操作は受信側の登録表で照合。
- 証明は既存 Cr の PASETO v4.public。署名済み claims = {typ:"cc.business.v2",iss,sub,aud,jti,iat,exp,consent,binding,intent,authEpoch,mfaRevision,credentialGeneration,revocationGeneration,authExpiresAt}。iss=issuer、sub=userId、aud=recipient。jti は操作ごとに一意。iat/exp は Cr の UTC ISO8601、exp は発行後 30 秒以内かつ同意・元ログイン・現行セッション期限以内。既存の固定済み Cr 検証鍵だけを使用。本人・役割・各世代を最新の本人照会および現地の所有権と照合。短命な不透明 grantRef を subject_auth で渡し、署名済み証明は検証者だけが扱う。

## action と payload（v="cc.business.v2"）
- grant {v,operatorToken,consentId,revision,binding,intent} → {grantRef,expiresAt}。同意は事前に Cr の本人画面で確定。Cr は本人、現行登録、同意、受信接続、意図、失効を確認。同一 requestId・同内容の再送で別資格を作らない。
- grant_verify {v,grantRef,binding,intent} → {proof}。認証済み登録先のみ照会。原期限を延長しない。取消・不通・世代不一致は証明を返さない。
- grant_revoke {v,operatorToken,consentId,revision} → {revoked:true,revision}。本人または正式取消権者のみ。同一要求の再送は同じ結果。Cr は全派生許可を無効にし通知。通知欠損・接続断は停止。
- grant_rebind {v,operatorToken,consentId,revision,binding,previousGeneration} → {generation}。Cr は有効な本人と送信者証明を再確認し旧接続を失効。新しい業務許可は別途 grant。再接続券は最長 300 秒の一回用、270 秒で更新、業務利用不可。同意・期限・予算・回数のリセット禁止。
- エラーは 400 malformed、401 unauthenticated、403 denied、409 conflict、410 expired、429 exhausted、503 unavailable。詳細な個人情報・証明・参照を出力しない。Cr 不通・失効時は新規処理と未送信応答を停止。

## 会計・例外
Cr は署名・同意・取消と接続世代を管理。単一登録 Cc が consentId ごとの唯一の永続予算正本。Nexus は Cc の予約と同一本人・許可を必要とし、二重課金を行わない。Cc は全操作を一回に制限、delegate のみ回数と上限額を同一トランザクションで予約。重複は再実行しない。確定額だけ支払い、未送信の確定失敗のみ予約を戻し、結果不明は保持して requestId で照合。期限後も既存の結果の内部照合は可能。別人・別組織は禁止。範囲拡張、管理権限、配備、起動停止、鍵、公開設定は対象外。個別再認証と既存の本人承認が必要。自動昇格なし。

## 検証用プロファイル（c879e534 の補足）
- Cr core の sign_claims が付加する kid も必須。フッターなし、鍵と kid は登録で固定。署名済みの本文と現行台帳を全項目で照合し、受信時に固定した Ct の生きた接続実体も再照合する。ID は英数字と .:_- の 1〜256 字。比較対象は上記の項目順に正規化済みのレコードを使う。認証情報や任意の未検証メタデータを永続化しない。
- 同意 ID は不変の範囲と上限を表す。旧同意の拡張・別主体への引継ぎ不可。変更は旧同意の停止と精算、個別の本人承認を経る。新規 ID の無制限発行は禁止。接続世代は単調増加し、同意の回数・金額は共有。grant_rebind 後は旧世代を Cr と Cc で先に停止してから受付再開する。
- Cc の SQLite は要求 ID、jti、同じ受信先の task/run/attempt を各一意にし、reserved → inflight → done を記録する。未送信を立証した reserved のみ aborted として回数・金額を戻す。inflight 以降は正規の実行結果を照合し、上限以内かつ同一の結果 ID・額なら冪等。同意の取消・Cr 不通時も内部精算を許す。失敗や照合不能を理由に再送しない。
- 受入には Cr の実同意と署名済み応答、送信者証明の実検証、取消通知・再束縛・受信側の失効同期、登録された Cc と Nexus の実操作表、認証済み精算、権限変更時の未送信停止を要する。隔離試験の kEcho/kWork は Celeritas のテスト用操作。正式 operation 番号や公開 API として登録しない。
