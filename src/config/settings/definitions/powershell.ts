/**
 * PowerShell 実行 (spec/feature/powershell-runner.md) の env 設定。
 *
 * 実行できる人と範囲を広げる値なので env だけで指定し、設定画面・API からは変えない。
 *
 * @implements CC-PSRUN-01
 * @implements CC-PSRUN-03
 */

import type { SettingDefinition } from "../types.js";

export const POWERSHELL_SETTINGS: readonly SettingDefinition[] = [
  {
    key: "workflow.powershell_operator_ids", section: "workflow",
    label: "PowerShell 実行: 実行者の Discord ユーザ ID",
    description: "/powershell と 👈 🙏 を実行できる本社の Discord ユーザ ID (カンマ区切り)。 社員名簿の執行役員でもある必要がある。 未設定なら誰も実行できない。 反映は再起動。",
    kind: "string", envName: "CONCORDIA_POWERSHELL_OPERATOR_IDS", dbKey: null, defaultValue: null, editable: false,
  },
  {
    key: "workflow.powershell_cwd", section: "workflow",
    label: "PowerShell 実行: 作業フォルダ",
    description: "コマンドを実行するフォルダ。 未指定なら Cc の workspace root。 存在しなければ実行しない。 反映は再起動。",
    kind: "string", envName: "CONCORDIA_POWERSHELL_CWD", dbKey: null, defaultValue: null, editable: false,
  },
  {
    key: "workflow.powershell_timeout_sec", section: "workflow",
    label: "PowerShell 実行: 時間制限 (秒)",
    description: "超えたらプロセスツリーごと停止する (1〜600、既定 60)。 反映は再起動。",
    kind: "integer", envName: "CONCORDIA_POWERSHELL_TIMEOUT_SEC", dbKey: null, defaultValue: 60, editable: false, minValue: 1, maxValue: 600,
  },
];
