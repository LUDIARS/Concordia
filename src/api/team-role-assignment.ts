import { Hono } from "hono";
import type { TeamsRepo } from "../db/teams-repo.js";
import type { AssignTeamRole } from "../team-role-assignments/assign.js";
import { TeamRoleAssignmentRequest } from "../team-role-assignments/request.js";

/** Mounted beside team PATCH under the same admin middleware. */
export function teamRoleAssignmentRouter(teams: TeamsRepo, assign?: AssignTeamRole): Hono {
  const app = new Hono();
  app.post("/:id/role-assignments", async (c) => {
    const request = TeamRoleAssignmentRequest.safeParse(await c.req.json().catch(() => null));
    if (!request.success) return c.json({ error: "invalid_role_assignment", detail: request.error.flatten() }, 400);
    const team = teams.find(c.req.param("id"));
    if (!team) return c.json({ error: "team_not_found" }, 404);
    if (!assign) return c.json({ error: "discord_unavailable" }, 503);
    const identity = c.get("concordiaWebIdentity");
    const result = await assign({
      teamId: team.id,
      actor: { source: "http", id: identity ? `cernere:${identity.userId}` : "local-admin" },
      request: request.data,
    });
    if (!("error" in result)) return c.json(result);
    if (result.error === "team_not_found") return c.json(result, 404);
    if (result.error === "discord_unavailable") return c.json(result, 503);
    return c.json(result, 409);
  });
  return app;
}
