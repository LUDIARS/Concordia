/** ルールの発話判断で使う型。描画設定とモデル選択は持たない。 */
export type ChatIntent =
  | "chitchat" // 雑談
  | "review" // 軽レビュー / 振り返り
  | "reply" // 他者発言への返信
  | "react" // 動作ログ等への反応
  | "notice" // 離脱通知などの軽い告知
  | "consult"; // 相談 / 確認
