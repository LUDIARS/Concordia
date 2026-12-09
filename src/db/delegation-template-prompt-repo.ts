/**
 * 委託テンプレートの本文 (prompt_template) を、 注入元エディタのトランザクションの中で読み書きする口。
 *
 * 注入元エディタ (control/major-inject-editor.ts) は、 テンプレ本文の書き換えと編集履歴
 * (MajorInjectRepo / major_inject_history) の追記を 1 つのトランザクションで行う。 DelegationRepo は
 * 口そのもの (DbPort) を受け取るので、 エディタのトランザクション (tx) に乗れるよう、 エディタが触る
 * 読み書きだけを DbQueryable の上に置く。 C-3 で残した同期の仮の口 (DelegationTemplatePromptSyncStore) の後継。
 *
 * SRP: エディタが要るテンプレ本文の読み書き (本文・編集印・一覧の見出し) だけ。
 */

import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";
import { canonicalTemplateCallName } from "../delegation/template-call-names.js";
import type { DelegationTemplateRow } from "./delegation-repo.js";

export class DelegationTemplatePromptRepo {
  constructor(private readonly db: DbQueryable) {}

  /** 同じ読み書きを tx の上で行う写し。 */
  on(tx: DbQueryable): DelegationTemplatePromptRepo {
    return tx === this.db ? this : new DelegationTemplatePromptRepo(tx);
  }

  findTemplate(id: string): Promise<DelegationTemplateRow | null> {
    return queryOne<DelegationTemplateRow>(this.db, `SELECT * FROM delegation_templates WHERE id = ?`, [id]);
  }

  async findTemplateByCallName(callName: string): Promise<DelegationTemplateRow | null> {
    const sql = `SELECT * FROM delegation_templates WHERE call_name = ?`;
    const row = await queryOne<DelegationTemplateRow>(this.db, sql, [callName]);
    if (row) return row;
    const canonical = canonicalTemplateCallName(callName);
    if (canonical === callName) return null;
    return queryOne<DelegationTemplateRow>(this.db, sql, [canonical]);
  }

  async isTemplatePromptEdited(templateId: string): Promise<boolean> {
    return Boolean(await queryOne(this.db, `SELECT 1 FROM delegation_template_prompt_edits WHERE template_id = ?`, [templateId]));
  }

  async markTemplatePromptEdited(templateId: string): Promise<void> {
    await this.db.exec(`INSERT INTO delegation_template_prompt_edits(template_id, updated_at)
      VALUES (?, ?) ON CONFLICT(template_id) DO NOTHING`, [templateId, Date.now()]);
  }

  listTemplateSummaries(): Promise<Array<{ id: string; title: string; input_schema: string }>> {
    return this.db.query<{ id: string; title: string; input_schema: string }>(
      `SELECT id, title, input_schema FROM delegation_templates ORDER BY sort_order ASC, call_name ASC`);
  }

  /** 本文だけを書き換える。 markPromptEdited が false でなければ手で編集した印も付ける。 */
  async updatePromptTemplate(id: string, promptTemplate: string, options: { markPromptEdited?: boolean } = {}): Promise<void> {
    const current = await this.findTemplate(id);
    if (!current) return;
    const now = Date.now();
    await this.db.exec(`UPDATE delegation_templates SET prompt_template = ?, updated_at = ? WHERE id = ?`, [promptTemplate, now, id]);
    if (options.markPromptEdited !== false && promptTemplate !== current.prompt_template) {
      await this.db.exec(`INSERT INTO delegation_template_prompt_edits(template_id, updated_at)
        VALUES (?, ?) ON CONFLICT(template_id) DO UPDATE SET updated_at=excluded.updated_at`, [id, now]);
    }
  }
}
