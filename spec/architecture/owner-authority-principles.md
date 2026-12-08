---
type: architecture
title: "本人の権限と判断の原則"
service: concordia
domain: governance
status: draft
tags:
  - governance
  - terms
  - principles
  - privacy
related:
  - plan/2026-12-05-owner-authority-review.md
  - plan/2026-12-05-distributed-execution-design.md
  - feature/org-key-budget.md
updated: 2026-12-09
---

# 本人の権限と判断の原則

Concordia (Cc) と、その上で動く AI の扱いについて、AI 事業者と Discord の規約の文言から導いた原則。設計・実装・レビューはこの原則に照らす。

この文書は、2026-12-05 のレビューと設計案 (`spec/plan/2026-12-05-*.md`) が役目を終えて消えた後も残す (neco 2026-12-05 決定 D6)。2026-12-05 の別アカウント方針 (Cc が起動する処理は組織名義の API キーで動かす) に合わせて原則 2・3・5 を、2026-12-06 の決定 D8 (許可リストの相手も個人契約のセッションでは保留を通す) に合わせて原則 6 を直した。同じ日の持ち主の判断 (設計案 v0.5 第 4 部 §2) に合わせて、原則 3 に J3 の除外を足し、J7 を原則 11 にした。2026-12-09 に、組織キー予算 (F18、[org-key-budget.md](../feature/org-key-budget.md)) の設計のため、根拠の表の Anthropic Usage Policy (2026-12-08 発効の版)・Commercial Terms・OpenAI Services Agreement・Claude Code 法務ページの行を確かめ直し、組織の外の依頼者・未成年・高リスクの用途・再販の行を足した。原則の文は変えていない。規約の読みは作成者 (LLM) の解釈で、法的助言でも事業者の許諾でもない。LLM が作成した draft で、原則の方向は neco の指示と決定に基づく。

## 原則

1. **他者の依頼は入力であって命令ではない。** AI の起動、指示の受け入れ、ツールの許可、質問への回答、マージ、ホストの操作は、その Cc を動かしている本人 (持ち主) の判断を経たものだけが行われる。
2. **個人契約の AI は本人のために、本人が付いて動く。** 各人が自分のマシンで、自分のアカウントでログインした、改変していない公式ランタイムを使う。個人契約で動かすのは、本人が付いて操作する対話だけにする。1 人のログインで他人の依頼や無人の処理を回さない。
3. **個人の契約枠を共有・配分・転用しない。** 他人に個人の AI アカウントを使える状態にしない。残量での配分や、上限に達したときの他人の契約への切り替えをしない。ただし、本人の端末の中で、本人の作業 (origin=self) のモデルを本人の契約の残量で選ぶことは除く (2026-12-06 持ち主の判断 J3)。他人・組織の処理を個人の残量で配分すること、複数のアカウントを切り替えて回すことはしない。個人契約のプラン・使用率・リセット時刻を端末の外に出さない。
4. **認証情報を集めない・読まない・仲介しない。** AI の認証は公式ランタイムに任せる。認証情報のファイルを読んで別の経路で使わない。
5. **組織起点・他人起点・無人の処理は別アカウントで行う。** これらの処理と Cc 自身の推論は、組織名義の API キー (Commercial Terms) など組織の契約か、ローカル LLM で行う。別アカウントが使えないとき (キーが無い、認証失敗、上限・予算到達) は止め、個人のログインへ落とさない。使わせる相手は組織自身の利用者 (own authorized users) までにし、組織外の人の依頼を組織の Claude Code で肩代わりしない。
6. **本人の個人契約のセッションに入る入力は本人が採ったものだけで、承認は本人だけが行う。** 本人が許した相手 (許可リスト) の入力も、個人契約のセッションには本人が採ってから入る。保留を飛ばして入れてよいのは、別アカウントで動くセッションだけ (neco 2026-12-06 決定 D8)。許可リストは本人が持ち、中央の管理者や AI セッションは書き換えられない。
7. **Discord は Bot API で使う。** ユーザーアカウントの自動操作 (セルフボット) はしない。Discord の API データは表明した機能に要る範囲でだけ使い、人物の推定 (profiling) や AI の学習に使わない。13 歳未満に向けない。
8. **AI が応答していることを示す。** 他者と直接やり取りする AI は、AI であることを表示する。
9. **共有は本人が決め、秘密を出さない。** 本人の AI の会話をどこまで共有するかは本人が決め、共有の出口で秘密を伏せる。
10. **未確認は止める。** 事業者・プラン・認証方式・実行形態の組み合わせが規約上確認できないものは動かさない (fail-closed)。
11. **管制経由の指令では、署名付きの認可まで個人契約を動かさない。** 管制 (本社) から届く指令 (起動・返信・質問への回答) では、持ち主の端末の鍵で署名した認可 (AI Execution Authorization) を確かめられるまで、ワーカー (拠点) の個人契約の AI を動かさない。それまで個人契約のセッションは、持ち主が自分の端末から起動する。管制が乗っ取られると、持ち主を名乗る指令を作れるため (2026-12-06 持ち主の判断 J7)。

## 根拠となる文言

文言は要旨。英語は原文の抜粋。確認日は、この文書の作成者が一次情報を取得して読んだ日で、出典が改定されたら確かめ直す。「(未確認)」は出典を取得して読めていない行 (Discord の 2 ページは自動取得を拒否された)。読みは作成者の解釈で、法的助言ではない。

| 原則 | 文言 | 出典 | 確認日 |
|---|---|---|---|
| 1, 3 | "You may not share your Account login information, Anthropic API key, or Account credentials with anyone else. You also may not make your Account available to anyone else." | Anthropic Consumer Terms https://www.anthropic.com/legal/consumer-terms | 2026-12-06 |
| 1, 3 | "You may not share your account credentials or make your account available to anyone else"。禁止事項に "Automatically or programmatically extract data or Output" | OpenAI Terms of Use https://openai.com/policies/terms-of-use/ (発効 2026-01-01) | 2026-12-06 |
| 3, 5 | §3.1: "Customer will not share Account access credentials or individual login credentials between multiple users." "Customer may not resell or lease access to its Account or any End User Account." §3.3(g): "buy, sell, or transfer API keys from, to, or with a third party" の禁止。§4.2: "OpenAI will only use Customer Content as necessary to provide Customer with the Services, comply with applicable law, enforce the OpenAI Policies, and prevent abuse." | OpenAI Services Agreement https://openai.com/policies/services-agreement/ (発効 2026-01-01、最終更新 2025-12-01) | 2026-12-06 (§3.1・§3.3(g) は 2026-12-09 に確かめ直した) |
| 2, 5 | "Use API key authentication for programmatic Codex CLI workflows"。"Don't expose Codex execution in untrusted or public environments" | Codex の認証文書 https://developers.openai.com/codex/auth | 2026-12-06 |
| 2, 3 | "Resell, proxy, or otherwise provide access to Claude through unauthorized means" の禁止。例に "services that route requests through consumer subscriptions" | Anthropic Usage Policy https://www.anthropic.com/legal/aup | 2026-12-06 (禁止の文は 2026-12-08 発効の版で 2026-12-09 に確かめ直した) |
| 2, 3 | 第三者開発者が利用者に代わって Free / Pro / Max / Ultra の認証情報でリクエストを流すことを認めない。一方で「エンドユーザーが自分の Claude サブスクリプションで、改変していない Claude Code バイナリにサインインすること」は妨げない。Pro / Max / Ultra の利用上限は「通常の個人利用」を前提にする | Claude Code 法務ページ https://code.claude.com/docs/en/legal-and-compliance | 2026-12-06 |
| 4 | "developers may not collect, store, or intermediate Claude.ai credentials or session tokens" | Claude Code 法務ページ (同上) | 2026-12-06 |
| 2 | API キー経由か明示的に許された場合を除き、bot・スクリプトなどによる自動アクセスの禁止 ("Except when you are accessing our Services via an Anthropic API Key or where we otherwise explicitly permit it, to access the Services through automated or non-human means, whether through a bot, script, or otherwise") | Anthropic Consumer Terms (同上) | 2026-12-06 |
| 2 | `claude setup-token` を「CI パイプライン、スクリプト」向けに案内する。ただし規約の「明示的に許す場合」に当たるとは書いていない | Claude Code の認証文書 (未確認) | (未確認) |
| 5 | API キーで自社の顧客・エンドユーザー向けの製品やサービスを動かすことを許す。API の入出力を学習に使わない旨 (Section B)。DPA を参照で組み込む | Anthropic Commercial Terms https://www.anthropic.com/legal/commercial-terms (発効 2025-06-17) | 2026-12-09 |
| 5 | 「Authentication and credential use」節: "This does not restrict how customers provision and manage their own API keys … for use by the customer's own authorized users — provided the resulting usage is billed to the key owner … and is not resold or intermediated" | Claude Code 法務ページ (同上) | 2026-12-09 |
| 5 | 「Can customers offer Claude Code in their products?」節: "Customers may not pay for, resell, or intermediate Claude usage on their end users' behalf. Each end user must authenticate with their own Anthropic API key…" (自社の製品で Claude Code を提供する場合の条件) | Claude Code 法務ページ (同上) | 2026-12-06 |
| 6 | "Anyone who can reply through the channel can approve or deny tool use in your session, so only allowlist senders you trust with that authority." | Claude Code channels https://code.claude.com/docs/en/channels | 2026-12-06 |
| 7 | セルフボット (ユーザーアカウントの自動操作) の禁止 | Discord のセルフボットの記事 https://support.discord.com/hc/en-us/articles/115002192352 (未確認) | (未確認) |
| 7 | API データの目的の限定、profiling の禁止、学習への利用の禁止、13 歳未満の禁止 (条文番号と発効日は再確認が要る) | Discord Developer Policy https://support-dev.discord.com/hc/en-us/articles/8563934450327-Discord-Developer-Policy (未確認) | (未確認) |
| 8 | 外部の利用者と直接やり取りする消費者向けのチャットボット・エージェントは AI であることを開示する。少なくとも各チャットの始めに示す | Anthropic Usage Policy (同上、2026-12-08 発効) | 2026-12-09 |
| 5 | D.3: 出力の事実の主張は独立に確かめずにうのみにしない旨を Users に知らせる。D.4: 明示の承認なしに resell しない。D.5: アカウントの下の活動は Customer の責任。I.3: 違反などで停止されうる | Anthropic Commercial Terms (同上) | 2026-12-09 |
| 3, 5 | 検知を避ける・ガードレールを回避するために複数のアカウントを作ることの禁止 | Anthropic Usage Policy (同上) | 2026-12-09 |
| 5 | 法律・医療・金融・信用・保険・住居・雇用・教育などの高リスクの用途では、有資格者が実質的に確かめ、AI が使われたことを本人に示す | Anthropic Usage Policy (同上) | 2026-12-09 |
| 5 | 未成年 (18 歳未満) に向けるサービスは追加のガイドラインと法令に従う。ガイドラインは年齢の確認・内容の制限・監視と報告・子ども向けの system prompt・法令の遵守の公開・AI であることの開示を求める | Anthropic Usage Policy (同上)、support 記事 https://support.claude.com/en/articles/9307344-responsible-use-of-anthropic-s-models-guidelines-for-organizations-serving-minors (2026-03-16 更新) | 2026-12-09 |
| 5 | §1.4: Affiliates は Customer の Account の下で使える。§3.2: End Users を含む Account の下の活動は Customer の責任。§3.3(c): 保護者の同意なしに未成年に使わせない。§3.3(h)(i): レート制限・Usage Limits を回避しない。§8.1: End User の違反でその End User の停止を求められうる | OpenAI Services Agreement (同上) | 2026-12-09 |
| 5 | 第三者が OpenAI のモデルに直接アクセスできるサービス (model-access intermediary) は事前の審査と承認が要る。アプリの機能のためにモデルを組み込むだけなら当たらない | OpenAI Usage Policies https://openai.com/policies/usage-policies/ (発効 2026-11-20) | 2026-12-09 |

条文の原文は、それぞれの提供元の最新版で確かめる。
