# Cr の本人確認から Cc の操作を承認する（隔離案）
> 2027-01-02 改訂。通常の同一本人 Nexus 接続・読取・委託は [初回同意契約](cc-business-grant-v2.md) を優先。下記の都度再認証は旧 v1 経路と重要操作に限定する。v1 の資格から v2 への昇格は禁止。
UX-CC-PRODUCT / CC-AUTH-01 ・ [web-access](../domains/web-access.domain.json) ・ 未配線、発行不可

本人が Cc で対象と操作を確認し、承認した範囲だけを現在の接続で使う。Cr は本人・所属・同意・失効、Cc は既存 owner・管理権・登録先・承認台帳、Nexus は接続先所有者・実行上限、Ct は受信接続を管理する。権限は全条件の積。未指定・未知・ワイルドカードは拒否。初回 owner 固定と既存 owner は変更しない。

### 境界と追加 API 案

1. 現行 Cr の /ws/project で operator.login と verify を照合する。operator:identity は本人照会専用。Cc の matches_operator と cernere_link.cpp の保留を維持し、包括管理 cookie を作らない。
2. 追加候補は同じ認証済みチャネルの operator.grant、operator.grant_verify、operator.grant_rebind、operator.grant_revoke。人間は Cr の保護画面で対象と上限を確認。Cc は要求 ID・登録先・単一 scope・操作版・対象と制約の参照を送る。Cr は主体をセッションから確定し、本人同意と登録済み受信先を照合。自己申告の owner、role、同意済みフラグは受理しない。
3. 戻りは短命の不透明な参照。受信サービスが認証済み照会で取得する正本は grant ID、同意 ID と版、issuer・sub UUID・tenantKind/Id・membershipRole・projectKey、元認証 ID と世代群、aud（サービス＋個別登録先）、相手サービス・相手鍵・接続世代、scope、操作と版、対象と制約の固定版、iat/exp（秒）。Ct の受信接続実体は各受信側だけで保持。別 hop に参照を転送しない。
4. Cc は Cr の最新照会と独立に現行の台帳・本人権限・実要求を照合。Ct peer_check の後で接続実体と操作番号・版を検証。Nexus は専用 aud で再確認し VerifiedOwnerGrant と owner_verifier、routing::delegate の判定を全て要求する。SFPC v4 は変更しない。参照、認証情報、個人情報、本文はログに残さない。
5. grant_verify は参照と観測した宛先・接続・操作を照会し、失効時は主体情報を返さない。grant_revoke は本人または正式な取消権者が同意版を進め、配下の許可を全失効させる冪等操作。grant_rebind は旧世代を閉じ、新たな本人確認結果と存続中の同意から新参照を確定。旧参照だけでは再開不可。Cr の確認は Ct コールバック外で実施し、Caller.authorize は現在のローカル状態と単調時計の上限で非同期配信を再判定。失効通知断・鮮度不明時は拒否。

|受信側と scope 案|必要な対象と許可|
|---|---|
|cc / cc:admin:read|本人の管理画面のみ。fronts.list または joins.list を個別指定|
|cc / cc:join:approve、cc:join:deny、cc:join:revoke|既存 /v1/admin/federation-joins の申請 ID と動詞。既存の確認コード等も必須|
|cc / cc:front:approve、cc:front:stop|/v1/admin/fronts の登録 ID と動詞。上記管理操作は人間・同一組織の既存 owner・Origin/CSRF 検証。変更ごとに本人のパスキー再確認|
|nexus / nexus:connect、nexus:read、nexus:delegate|各々接続・指定状態読取・単一委託。登録 owner の issuer/UUID/tenant 一致。委託は本人再確認と route 全項目、task/run/attempt、データ区分、費用枠を固定。接続承認だけで委託不可|
|cc-front / cards:read、events:read、sessions:read、loops:read|各 *.list の明示した 1 件と承認済みグループ。events は出典の権限も必要。Sites に Cr 参照を渡さず Cc 内で判定|

Sites は登録 kind=site、本人限定、Origin は https://site.example に完全一致、redirect は同一 Origin の /auth-callback.html。/fronts/authorize、state、S256 PKCE、/oauth/token、/front/v1 の既存認可を維持。管理・実行・任意配信は許可しない。

### 失効・隔離受入

- 期限案は読取・接続 60 秒、変更・委託 30 秒以内かつ元認証・同意以前。接続継続中も操作、確定、送出・push 直前に再照合。本人不明 401、範囲不一致 403、Cr 不通 503 で保留。失効時は待機中の送出も停止。
- 再接続専用券は最大 300 秒、270 秒で更新、送信者証明付き一回用。新接続は現在の Cr と台帳で再束縛、旧世代を失効。変更・委託は自動再送禁止。結果不明は元要求 ID で照合。
- 隔離候補は受信側判定と同一プロセス内の単一予約のみ。正式受入には認証済み発行・取消、実接続の両 hop、独立した台帳との照合、永続的な消費と業務確定の同一トランザクション、再起動・同時実行・遅延 push・失効・別所有者・Sites 越境拒否を合成本人で確認する。未成立時は従来の保留を維持。
