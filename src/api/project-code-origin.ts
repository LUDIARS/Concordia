import { Hono } from "hono";
import type { ProjectCodeRow } from "../db/project-codes-repo.js";
import { ownerRepoFromOrigin } from "./project-revisor-record.js";

// @implements spec/feature/project-code-registry.md — 操作面 / 登録元の照会 (CC-PCR-ORIGIN-01)

/** 照会に答える形。 監査項目・パス・通知設定は持たない。 */
export interface ProjectCodeOriginView {
  code: string;
  /** 資格情報を含まない GitHub の URL。 未設定、 または GitHub の形でない値は null。 */
  repo_origin: string | null;
}

const CODE_PATTERN = /^[A-Za-z][A-Za-z0-9-]{0,31}$/;

/**
 * 登録の行から、 照会に返す項目だけを取り出す。
 * GitHub の URL として読めない保存値 (資格情報付きの古い値など) は返さない。
 */
export function toProjectCodeOriginView(row: Pick<ProjectCodeRow, "code" | "repo_origin">): ProjectCodeOriginView {
  const origin = row.repo_origin?.trim() ?? "";
  return {
    code: row.code,
    repo_origin: ownerRepoFromOrigin(origin) !== null ? origin : null,
  };
}

export interface ProjectCodeOriginRouterDeps {
  repo: { findByCode: (code: string) => ProjectCodeRow | null };
}

/**
 * GET /:code/origin — project code から登録元の repo origin を引く読み取り専用の口。
 * Revisor の Praesidium が Structor のヘッダの出所を確かめるのに使う。 ほかの /v1 の読み取りと
 * 同じく loopback の信頼境界に置き、 トークンは求めない (書き込みが無いため)。
 */
export function projectCodeOriginRouter(deps: ProjectCodeOriginRouterDeps): Hono {
  const app = new Hono();
  app.get("/:code/origin", (c) => {
    const code = c.req.param("code");
    if (!CODE_PATTERN.test(code)) return c.json({ error: "invalid_project_code" }, 400);
    const row = deps.repo.findByCode(code);
    if (!row) return c.json({ error: "project_code_not_found" }, 404);
    return c.json(toProjectCodeOriginView(row));
  });
  return app;
}
