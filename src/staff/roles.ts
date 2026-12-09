/**
 * 社員名簿の役職 → 権限モデル (純関数のみ)。
 *
 * 「LLM に触れた platform ユーザ」は全員 staff_members に記録され、 役職に応じて
 * 権限が付く。 リアクションワークフロー側に allowlist を置くのをやめ、 ここを唯一の
 * 判定源にする (spec/feature/staff-roster.md)。
 *
 *   ヒラ社員 (staff)     : 未登録 / 権限なし。 会話 (chat / inject)・リアクション
 *                          ワークフローの発火・セッションの spawn ができる。
 *   管理職   (manager)   : セッションの運用操作 (effort 変更・プラン判断など)・end-session と
 *                          PR のマージができる。
 *   執行役員 (executive) : Cc の管理権限 = キルスイッチ (サービス起動/再起動) ができる。
 *                          ホストの PowerShell 実行は、さらに実行者に指定された人だけ。
 *
 * リアクションワークフローは**指示の簡略化**であって権限ではない (neco 2026-08-01)。
 * 絵文字は誰でも押せるが、 その指示が実行できるとは限らない — 中身が spawn や merge を
 * 要求するなら、 そこで改めて役職が問われる。
 *
 * 役職は上位が下位を包含する (executive は manager の権限も持つ)。
 */

export type StaffRole = "staff" | "manager" | "executive";

export const STAFF_ROLES: readonly StaffRole[] = ["staff", "manager", "executive"];

/** 役職の序列。 大きいほど上位。 */
const ROLE_RANK: Record<StaffRole, number> = {
  staff: 0,
  manager: 1,
  executive: 2,
};

/** 役職の日本語表示名 (WebUI / Discord 応答の両方で使う)。 */
export const STAFF_ROLE_LABEL: Record<StaffRole, string> = {
  staff: "ヒラ社員",
  manager: "管理職",
  executive: "執行役員",
};

/**
 * 権限が必要な操作。 「マニュアルを逐次作るのは面倒」 という要求により、 操作ごとの
 * 細かい設定は持たず、 ここの固定表 (操作 → 必要役職) だけで決める。
 */
export type StaffCapability =
  /** 会話 (chat 投稿 / セッションへの inject)。 未登録でも可。 */
  | "converse"
  /**
   * リアクションワークフローの発火。 これは「指示の簡略化」であって権限ではない
   * (neco 2026-08-01)。 誰が押してもよく、 指示の中身が要求する権限は別途課される。
   */
  | "reaction_workflow"
  /** セッションの spawn (/spawn・Session forum・相談・コントロールパネル・🤝 delegate-task)。 */
  | "session_spawn"
  /**
   * 起動以外のセッション運用操作。 effort の変更・プランの判断・訂正の登録・Test forum の実行設定・
   * `/project-code add`・ドメインレビュー回答の記録・管理面 (スプリント対話 / 雑務 / 経営)。
   * 起動を承認なしにしたとき (2026-10-03) に、 これらを session_spawn から切り離して管理職に残した。
   */
  | "session_control"
  /** セッションの end-session (/end-session・コントロールパネル)。 */
  | "session_end"
  /** PR のマージ (🔀 🚀 merge-pr・🔄 sync-project-main-after-merge)。 */
  | "merge_pr"
  /** キルスイッチ = Excubitor 経由のサービス起動 / 再起動 (/ex-run・/ex-reboot)。 */
  | "kill_switch"
  /** Cc のホストで PowerShell を実行 (/powershell・👈 🙏)。 実行者の指定も別に要る。 */
  | "host_shell"
  /** 📚 リアクションで記事をナレッジフローへ取り込む。 */
  | "knowledge_intake";

export const STAFF_CAPABILITIES: readonly StaffCapability[] = [
  "converse",
  "reaction_workflow",
  "session_spawn",
  "session_control",
  "session_end",
  "merge_pr",
  "kill_switch",
  "host_shell",
  "knowledge_intake",
];

/** 各操作に必要な最低役職。 */
export const CAPABILITY_MIN_ROLE: Record<StaffCapability, StaffRole> = {
  converse: "staff",
  // リアクションワークフローは「指示の簡略化」であって権限ではない (neco 2026-08-01)。
  // 誰が絵文字を押してもよく、 その指示が実際に実行できるかは中身が要求する権限で決まる。
  // 例: 🔀 (merge-pr) は merge_pr、 🤝 (delegate-task) は session_spawn を別途要求する。
  reaction_workflow: "staff",
  // 起動は承認なしでヒラ社員から行える (2026-10-03 neco 指示: AI 予算の導入に伴い spawn の
  // 権限承認を不要にする)。 旧の月次予算 (usage-budgets.md) は外した (org-key-budget.md §11 の B10)。 会社ごとの同時セッション上限は組織キーの
  // セッションだけを数える形に移した (org-key-budget.md §6.1 の 5・D8)。
  session_spawn: "staff",
  session_control: "manager",
  session_end: "manager",
  // マージは着地させる破壊的操作なので end と同じ管理職以上に置く。
  merge_pr: "manager",
  kill_switch: "executive",
  // 任意のコマンドがホストで動くので最上位に置く (powershell-runner.md CC-PSRUN-01)。
  host_shell: "executive",
  // 1 件ごとに本文取得・裏付け検索・評価の委託が走るので管理職以上 (slack-knowledge-flow.md KF-9)。
  knowledge_intake: "manager",
};

/** 操作の日本語説明 (WebUI の権限表に出す)。 */
export const CAPABILITY_LABEL: Record<StaffCapability, string> = {
  converse: "会話 (chat / inject)",
  reaction_workflow: "リアクションワークフローの発火 (指示の簡略化)",
  session_spawn: "セッションの起動 (spawn)",
  session_control: "セッションの運用操作 (effort 変更・プラン判断・訂正・実行設定・管理面)",
  session_end: "セッションの終了 (end-session)",
  merge_pr: "PR のマージ",
  kill_switch: "キルスイッチ (サービス起動・再起動)",
  host_shell: "ホストの PowerShell 実行 (実行者の指定も必要)",
  knowledge_intake: "ナレッジ取り込み (📚 リアクション)",
};

export function isStaffRole(value: unknown): value is StaffRole {
  return typeof value === "string" && (STAFF_ROLES as readonly string[]).includes(value);
}

/** role が minimum 以上か。 未登録 (null) は staff 相当として扱う。 */
export function roleAtLeast(role: StaffRole | null | undefined, minimum: StaffRole): boolean {
  return ROLE_RANK[role ?? "staff"] >= ROLE_RANK[minimum];
}

/**
 * 未登録ユーザ (role=null) は staff 相当 = 会話のみ許可。 これにより
 * 「登録されていない人間は基本的に会話は出来るが権限が必要な操作は Deny」 になる。
 */
export function capabilityAllowed(
  role: StaffRole | null | undefined,
  capability: StaffCapability,
): boolean {
  return roleAtLeast(role, CAPABILITY_MIN_ROLE[capability]);
}

/** 役職ごとに許可される操作の一覧 (WebUI の説明表示用)。 */
export function capabilitiesForRole(role: StaffRole): StaffCapability[] {
  return STAFF_CAPABILITIES.filter((capability) => capabilityAllowed(role, capability));
}
