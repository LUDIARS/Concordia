import { parseDepartmentSettings } from "../../departments/settings.js";

/** Without a selected department, use the strictest configured Consult threshold in the guild's organization. */
export function hideoutApproverRole(departments: readonly { settings_json: string }[]): "manager" | "executive" {
  const settings = departments.map(department => parseDepartmentSettings(department.settings_json).private);
  return settings.some(setting => setting.enabled && setting.approver_min_role === "executive") ? "executive" : "manager";
}
