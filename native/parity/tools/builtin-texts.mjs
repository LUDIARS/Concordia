// 組織の辞書が初めから持つ文を TS 版から集める (native/tools/dictionary_texts.mjs と dictionary-more.mjs が使う)。
// load は TS 版のモジュールを読む関数、read はリポジトリのファイルを読む関数。
export const FILES = [
  { id: "rules.session_work", label: "セッション作業ルール", path: "rule/session-work.md" },
  { id: "rules.shared_context", label: "共有資料選択ルール", path: "rule/shared-context.md" },
  { id: "rules.session_work_phase", label: "作業段階スキル", path: "skills/session-work-phase/SKILL.md" },
  { id: "rules.session_followup", label: "セッション継続スキル", path: "skills/session-followup/SKILL.md" },
];
const MANUAL_KEYS = { 設計相談: "design", 実装: "implementation", レビュー: "review", テスト: "test", 雑用: "chore" };

export async function builtinTexts(load, read) {
  const { MAJOR_INJECT_DEFINITIONS } = await load("control/major-inject-catalog.ts");
  const { DEFAULT_MANUALS } = await load("control/inject-manual-seed.ts");
  const { INJECT_MANUAL_KINDS } = await load("db/inject-manuals-repo.ts");
  const { USE_CASE_FORMAT_KEYS, USE_CASE_FORMATS } = await load("dialogue/formats.ts");
  return {
    definitions: MAJOR_INJECT_DEFINITIONS.map(({ id, label, workflow, case: caseId, apply_scope, scope_kind, apply_when, placeholders, required_placeholders, default_content }) =>
      ({ id, label, workflow, case: caseId, apply_scope, scope_kind: scope_kind ?? "basic", ...(apply_when === undefined ? {} : { apply_when }), placeholders, required_placeholders, default_content })),
    files: FILES.map((file) => ({ ...file, content: read(file.path) })),
    manuals: INJECT_MANUAL_KINDS.map((kind) => ({ key: MANUAL_KEYS[kind], kind, content: DEFAULT_MANUALS[kind] })),
    formats: USE_CASE_FORMAT_KEYS.map((key) => USE_CASE_FORMATS[key]),
  };
}
