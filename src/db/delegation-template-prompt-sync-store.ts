/**
 * 委託テンプレートの本文 (prompt_template) を同期で読み書きする口 (注入元エディタ専用の仮の口)。
 *
 * DelegationRepo は口 (DbPort) へ移って非同期になった。 一方で注入元エディタ
 * (control/major-inject-editor.ts) は、 テンプレ本文の書き換えと編集履歴
 * (MajorInjectRepo / major_inject_history) の追記を 1 つの同期のトランザクションで行う。
 * 同じトランザクションの書き込みは一緒に移す決まりなので (spec/design/db-port.md §8)、
 * MajorInjectRepo を口へ移す段 (C-5) まで、 エディタが触るテンプレの読み書きだけを
 * ここで同期のまま残す。
 *
 * SRP: エディタが要るテンプレ本文の読み書き (本文・編集印・一覧の見出し) だけ。
 */

import type Database from "better-sqlite3";
import { canonicalTemplateCallName } from "../delegation/template-call-names.js";
import type { DelegationTemplateRow } from "./delegation-repo.js";

export interface DelegationTemplatePromptStore {
  findTemplate(id: string): DelegationTemplateRow | null;
  findTemplateByCallName(callName: string): DelegationTemplateRow | null;
  isTemplatePromptEdited(templateId: string): boolean;
  markTemplatePromptEdited(templateId: string): void;
  listTemplateSummaries(): Array<{ id: string; title: string; input_schema: string }>;
  /** 本文だけを書き換える。 markPromptEdited が false でなければ手で編集した印も付ける。 */
  updatePromptTemplate(id: string, promptTemplate: string, options?: { markPromptEdited?: boolean }): void;
}

export class DelegationTemplatePromptSyncStore implements DelegationTemplatePromptStore {
  constructor(private readonly db: Database.Database) {}

  findTemplate(id: string): DelegationTemplateRow | null {
    return (this.db.prepare(`SELECT * FROM delegation_templates WHERE id = ?`).get(id) as DelegationTemplateRow | undefined) ?? null;
  }

  findTemplateByCallName(callName: string): DelegationTemplateRow | null {
    const select = this.db.prepare(`SELECT * FROM delegation_templates WHERE call_name = ?`);
    const row = select.get(callName) as DelegationTemplateRow | undefined;
    if (row) return row;
    const canonical = canonicalTemplateCallName(callName);
    if (canonical === callName) return null;
    return (select.get(canonical) as DelegationTemplateRow | undefined) ?? null;
  }

  isTemplatePromptEdited(templateId: string): boolean {
    return !!this.db.prepare(`SELECT 1 FROM delegation_template_prompt_edits WHERE template_id = ?`).get(templateId);
  }

  markTemplatePromptEdited(templateId: string): void {
    this.db.prepare(`INSERT INTO delegation_template_prompt_edits(template_id, updated_at)
      VALUES (?, ?) ON CONFLICT(template_id) DO NOTHING`).run(templateId, Date.now());
  }

  listTemplateSummaries(): Array<{ id: string; title: string; input_schema: string }> {
    return this.db.prepare(`SELECT id, title, input_schema FROM delegation_templates ORDER BY sort_order ASC, call_name ASC`)
      .all() as Array<{ id: string; title: string; input_schema: string }>;
  }

  updatePromptTemplate(id: string, promptTemplate: string, options: { markPromptEdited?: boolean } = {}): void {
    const current = this.findTemplate(id);
    if (!current) return;
    const now = Date.now();
    this.db.prepare(`UPDATE delegation_templates SET prompt_template = ?, updated_at = ? WHERE id = ?`)
      .run(promptTemplate, now, id);
    if (options.markPromptEdited !== false && promptTemplate !== current.prompt_template) {
      this.db.prepare(`INSERT INTO delegation_template_prompt_edits(template_id, updated_at)
        VALUES (?, ?) ON CONFLICT(template_id) DO UPDATE SET updated_at=excluded.updated_at`).run(id, now);
    }
  }
}
