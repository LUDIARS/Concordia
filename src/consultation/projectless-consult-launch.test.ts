import { describe, expect, it, vi } from "vitest";
import { join } from "node:path";
import type { DepartmentRow } from "../db/departments-repo.js";
import { resolveProjectlessConsultLaunch } from "./projectless-consult-launch.js";

function department(overrides: Partial<DepartmentRow> = {}): DepartmentRow {
  return {
    id: "dept_1",
    subsidiary_id: "glab",
    name: "技術相談課",
    slug: "tech-consulting",
    description: "",
    settings_json: "{}",
    rules_text: "",
    sort_order: 0,
    use_case_id: "uc_qa",
    is_default: 0,
    discord_forum_id: null,
    archived_at: null,
    created_at: 1,
    updated_at: 1,
    ...overrides,
  } as DepartmentRow;
}

function ports(workMode = "read-only") {
  return {
    useCase: vi.fn(() => ({ work_mode: workMode, archived_at: null })),
    workspaceRoot: "/srv/cw",
    attachmentTempRoot: "/tmp/t",
  };
}

describe("resolveProjectlessConsultLaunch", () => {
  it("子会社の読み取り専用・プロジェクト無しの部署は役職フォルダと相談者の添付の置き場所を返す (CLI の準備はしない)", async () => {
    const result = await resolveProjectlessConsultLaunch({
      subsidiaryId: "glab", department: department(), specifiedScope: [],
      roleTitle: "サウンドクリエイター", requesterDiscordUserId: "123456789012345678",
    }, ports());
    expect(result).toEqual({
      kind: "consult-workspace",
      cwd: join("/srv/cw", "sound"),
      attachmentDir: join("/tmp/t", "concordia-consult-attachments", "123456789012345678"),
    });
  });

  it("本社の相談部署も同じく相談として起動する。 Discord 以外の起動は添付の置き場所を持たない", async () => {
    expect(await resolveProjectlessConsultLaunch(
      { subsidiaryId: null, department: department({ subsidiary_id: null }), specifiedScope: [], roleTitle: "エンジニア" }, ports(),
    )).toEqual({ kind: "consult-workspace", cwd: join("/srv/cw", "engineer"), attachmentDir: null });
  });

  it("本社で作業領域を明示した起動はその指定に従う", async () => {
    expect(await resolveProjectlessConsultLaunch(
      { subsidiaryId: null, department: department({ subsidiary_id: null }), specifiedScope: ["project"] }, ports(),
    )).toEqual({ kind: "none" });
  });

  it("部署なし・プロジェクトを持つ部署・編集可のユースケースは対象外", async () => {
    expect(await resolveProjectlessConsultLaunch({ subsidiaryId: "glab", department: null, specifiedScope: [] }, ports()))
      .toEqual({ kind: "none" });
    expect(await resolveProjectlessConsultLaunch({
      subsidiaryId: "glab", department: department({ settings_json: JSON.stringify({ projects: ["KonbiniDominant"] }) }), specifiedScope: [],
    }, ports())).toEqual({ kind: "none" });
    expect(await resolveProjectlessConsultLaunch({ subsidiaryId: "glab", department: department(), specifiedScope: [] }, ports("edit")))
      .toEqual({ kind: "none" });
  });

  it("作業領域を指定した子会社の起動要求は拒否する (CC-CONSULT-INV-07)", async () => {
    expect(await resolveProjectlessConsultLaunch({ subsidiaryId: "glab", department: department(), specifiedScope: ["cwd", "project"] }, ports()))
      .toEqual({ kind: "error", status: 400, error: "projectless_consult_scope_fixed: cwd,project" });
  });

  it("置き場所が未設定なら起動しない", async () => {
    expect(await resolveProjectlessConsultLaunch(
      { subsidiaryId: "glab", department: department(), specifiedScope: [] },
      { ...ports(), workspaceRoot: undefined },
    )).toEqual({ kind: "error", status: 503, error: "projectless_consult_workspace_unavailable" });
  });
});
