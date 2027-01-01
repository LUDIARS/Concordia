---
type: feature
title: "Web UI の公開ホストを Cloudflare ログイン 1 回で使う (Cernere 企業認証)"
service: concordia
domain: web-access
status: implemented
updated: 2026-10-15
related:
  - ./cernere-link.md
  - ./trust-boundaries.md
  - ../plan/2026-10-15-cf-cernere-sso.md
---

# Web UI の公開ホストを Cloudflare ログイン 1 回で使う

> 所属ドメイン: [`web-access`](../domains/web-access.domain.json)

設計: [../plan/2026-10-15-cf-cernere-sso.md](../plan/2026-10-15-cf-cernere-sso.md) (PR #3003)。
Cernere の Cloudflare 企業認証 (Cr `spec/feature/cloudflare-enterprise-sso.md`) に Cc を 1 つの managed project として乗せる。

## 価値・シナリオ

- UX-CC-W10: Cloudflare を通るときの 1 回のログイン (Cernere のパスキー) で Cc の画面に入れ、Cc は操作した人を特定できる。二重ログインをしない。
- UX-CC-S11: 公開ホストを開く → CF が Cernere のパスキー画面へ → 1 回ログイン → Cc の画面。Cernere 不通のときは公開ホストは拒否し、本社の Tailscale / loopback からは今までどおり入れる。組織から外れた・停止された人は次の要求から拒否される。

## 状態の所有者

利用者の身元・組織ロール・失効は Cernere が持つ。Cc は企業セッション token を `__Host-cc-sso` Cookie (Secure、HttpOnly、SameSite=Lax) に置くだけで、Web セッションには身元を保存しない。Cloud Work の本人同席操作には、検証済みの主体と組織をその要求の内部コンテキストで渡す。Colab 台帳は実行の所有者を保持する。

## 不変条件

- CC-SSO-INV-01: 公開ホスト宛ての要求は、Cernere が今有効と答えた企業セッションが無ければ拒否する。Cernere 不通も拒否 (ローカル判定へ fallback しない)。
- CC-SSO-INV-02: `cf-access-jwt-assertion` は Cc 自身では信用せず、Cernere へ渡して検証させる。`Cf-Access-Authenticated-User-Email` は使わない。
- CC-SSO-INV-03: loopback / Tailscale (Host が IP) の経路は今の信頼境界のまま。Host が公開ホストでなくても、トンネル由来のヘッダー (`cf-ray` / `cf-connecting-ip` / `cf-access-jwt-assertion`) があれば公開側として扱う。
- CC-SSO-INV-04: 公開ホストで通すのは組織ロールが owner / admin の人だけ。
- CC-SSO-INV-05 (C++ 版): 公開側でない要求は、Host が手元の名前 (数字の番地、`localhost`、1 語の名前、`.localhost`・`.local`・`.ts.net` で終わる名前、`CONCORDIA_LOCAL_HOST_NAMES` に書いた名前) のときだけ答える。ほかは、どの口に着く前にも 403 `host_not_allowed`。Host の無い要求は手元の道具とみなす。

## 設定

| env | 意味 |
|---|---|
| `CONCORDIA_WEB_PUBLIC_HOST` | 公開ホスト名。無ければ機能は無効 |
| `CONCORDIA_LOCAL_HOST_NAMES` | 手元の口を開くほかの名前 (カンマ区切り、C++ 版だけ)。変更には再起動が要る |
| `CERNERE_URL` | Cernere の URL (Excubitor が配る) |
| `CONCORDIA_CERNERE_PROJECT_KEY` / `_CLIENT_ID` / `_CLIENT_SECRET` | Cernere の managed project の資格情報 (Vault) |

公開ホストを有効にして Cernere の情報が欠けていれば起動を止める。
C++ 版で 3 つの資格情報を 1 つも書かなければ、この形ではなく[自動接続](cernere-link.md)になる (管理者のログインで登録と鍵の受け取りまで済ませる)。

## 境界と戻し方

- HTTP: `buildApp` の先頭ミドルウェア (応答キャッシュより前)。拒否応答の `cache-control: no-store` と Cookie 消去は、作った Response を後から書き換えず `c.header()` で応答の init に入れる。本番の `@hono/node-server` は global Response を軽量版に差し替え、本文を読むと init から作り直すため、後から足したヘッダーは消える (`src/web-sso/http-gate.test.ts` が同じ構成で検証する)。WS: `/ws` の upgrade で同じ判定。WS では Cookie を発行できないので login はせず、先に HTTP で画面を開いて置かれた Cookie だけを見る。
- Cernere への問い合わせは project WS (`/ws/project`) 1 本。project token は期限まで使い回す。拒否 (401/403) と不通 (503) を分けて返す。Cernere が障害や混雑で答えられないとき (`error.retryable` が `true`、載せない版は企業セッションの障害の決まった文) も不通として扱い、Cookie は消さない。
- 戻し方: `CONCORDIA_WEB_PUBLIC_HOST` を外すと今までの動作 (公開ホストは無い) に戻る。
