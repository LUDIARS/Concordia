/**
 * 本人が自分の残りを聞いたときに返す決まった文 (純関数の値)。
 *
 * - 持ち主の判断 D7: 当面は、 本人から求められたら持ち主が WebUI で見て伝える。 本人が自分で見る口 (`GET /v1/me/budget`) は
 *   F2 (利用者ごとの認証)・F7 (本人が自分の記録を見る手段) と一緒に作る。
 * - J4: 残量と費用は WebUI だけで見せる。 Discord・Slack には数値を出さない (ephemeral・DM を含む)。 この文にも数値・金額・割合を書かない。
 * - 会社・組織の段の状態にも触れない (他人の使用を推し量れる形にしない。 CC-OKB-INV-08)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §7.2・§12 (D7)
 */

export const SELF_BUDGET_GUIDANCE_TEXT =
  "AI の相談の上限と、いまどれだけ使っているかは、管理者が管理の画面で確かめて伝えます。知りたいときは管理者に問い合わせてください。" +
  "(この Bot では数値を出しません)";
