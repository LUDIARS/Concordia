/**
 * 後継セッション (relictor / handover / リポ担当) へ流す引き継ぎ inject の見出しと source の選択。
 *
 * 起動引数のファイルにも同じ文を書くため、 実体は control 層の successor-brief.ts にある。
 *
 * @implements spec/feature/session-auto-succession.md §3.4
 */

export { successorReinject } from "../../control/succession/successor-brief.js";
