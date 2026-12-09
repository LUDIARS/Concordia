import { BOUNTY_TRIAGE_CALL_NAME } from "../bounty/triage-template.js";
import type { DelegationTemplateRow } from "../db/delegation-repo.js";

export default {
  /** seed が保存した行 (seedDelegationTemplates の戻り値) のうち、 仕分けのテンプレートのモデルを見る。 */
  post(saved: readonly DelegationTemplateRow[]): boolean {
    return saved.find((row) => row.call_name === BOUNTY_TRIAGE_CALL_NAME)?.model === "sonnet";
  },
};
