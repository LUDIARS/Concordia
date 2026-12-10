/**
 * プロジェクトを持たない相談部署から起動するときの役職フォルダと添付の置き場所を決める
 * (spec/feature/tech-consultation.md §6)。
 *
 * admin spawn から呼ぶ application use case。 相談は Cc が API を直接呼んで動かす (2026-12-06 持ち主の判断、
 * spec/feature/separate-account-session.md)。 ここでは CLI の準備 (設定フォルダ・ログイン・ツール制限の引数) はせず、
 * 役職フォルダ (指示とスキルの読み元・セッションの作業フォルダ) と、 相談者の添付の置き場所だけを決める。
 * - 本社: 起動要求がプロジェクト・cwd・チーム等を指定していなければ相談として起動する。 指定があればその指定に従う (対象外)。
 * - 子会社: 作業領域の指定は拒否する。
 * 対象でなければ何もしない (プロジェクトを持つ部署・部署なしの起動は従来どおり)。
 *
 * - CC-CONSULT-INV-06: 相談として起動するのは、 読み取り専用で担当プロジェクトを持たない部署だけ。
 * - CC-CONSULT-INV-07: 子会社のその起動は呼び出し側が場所を選べない。
 *
 * @implements SPEC-CONSULT-PROJECTLESS
 */

import type { Awaitable } from "../shared/awaitable.js";
import { tmpdir } from "node:os";
import type { DepartmentRow } from "../db/departments-repo.js";
import { consultAttachmentDir } from "./consult-attachments.js";
import { parseDepartmentSettings } from "../departments/settings.js";
import {
  consultRoleWorkspace,
  isProjectlessConsultDepartment,
  type ProjectlessConsultInput,
} from "./projectless-consult.js";

export interface ProjectlessConsultLaunchRequest {
  subsidiaryId: string | null;
  department: DepartmentRow | null;
  /** 起動要求が作業領域を指定した項目 (project / cwd / team / branch / worktree / テンプレ prompt 注入)。 */
  specifiedScope: readonly string[];
  /** 事前ヒアリングの役職 (役職フォルダを決める)。 */
  roleTitle?: string | null;
  /** 相談者の Discord の個人 ID (添付の置き場所を決める)。 */
  requesterDiscordUserId?: string | null;
}

export interface ProjectlessConsultLaunchPorts {
  useCase(id: string): Awaitable<ProjectlessConsultInput["useCase"]>;
  /** 相談用ディレクトリの置き場所。 未設定ならこの起動は受けない。 */
  workspaceRoot: string | undefined;
  /** 相談部屋の添付の置き場所の親 (既定は OS の一時フォルダ。 Discord の受け取り側と揃える)。 */
  attachmentTempRoot?: string;
}

export type ProjectlessConsultLaunch =
  | { kind: "none" }
  | {
    kind: "consult-workspace";
    /** 役職フォルダ (セッションの作業フォルダ。 指示とスキルをここから読む)。 */
    cwd: string;
    /** 相談部屋の添付の置き場所 (Discord 以外からの起動は null)。 Cc が読んで発言に添えるのはこの中だけ。 */
    attachmentDir: string | null;
  }
  | { kind: "error"; status: 400 | 503; error: string };

export async function resolveProjectlessConsultLaunch(
  request: ProjectlessConsultLaunchRequest,
  ports: ProjectlessConsultLaunchPorts,
): Promise<ProjectlessConsultLaunch> {
  const { subsidiaryId, department } = request;
  if (!department) return { kind: "none" };
  let projects: readonly string[];
  try {
    projects = parseDepartmentSettings(department.settings_json).projects;
  } catch {
    // 壊れた設定の部署は部署の起動検証が先に止める。 ここで対象と誤認しない。
    return { kind: "none" };
  }
  const useCase = department.use_case_id ? await ports.useCase(department.use_case_id) : null;
  if (!isProjectlessConsultDepartment({ projects, useCase })) return { kind: "none" };
  if (request.specifiedScope.length > 0) {
    // 本社は明示した作業領域に従う。 子会社は場所を選ばせない。
    if (subsidiaryId === null) return { kind: "none" };
    return { kind: "error", status: 400, error: `projectless_consult_scope_fixed: ${request.specifiedScope.join(",")}` };
  }
  if (!ports.workspaceRoot) return { kind: "error", status: 503, error: "projectless_consult_workspace_unavailable" };
  return {
    kind: "consult-workspace",
    cwd: consultRoleWorkspace(ports.workspaceRoot, request.roleTitle),
    attachmentDir: consultAttachmentDir(ports.attachmentTempRoot ?? tmpdir(), request.requesterDiscordUserId),
  };
}
