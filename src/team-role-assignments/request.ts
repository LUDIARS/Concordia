import { z } from "zod";

export const TeamRoleName = z.string().trim().min(1).max(100)
  .refine(name => !name.startsWith("@") && !/[\u0000-\u001f]/.test(name));

export const TeamRoleNames = z.array(TeamRoleName)
  .max(20).refine(names => new Set(names).size === names.length);

export const TeamRoleAssignmentRequest = z.object({
  role_name: TeamRoleName,
  action: z.enum(["add", "remove"]),
  discord_user_ids: z.array(z.string().regex(/^[1-9][0-9]{16,19}$/)).min(1).max(50),
  dry_run: z.boolean().optional(),
  reason: z.string().trim().min(1).max(400),
}).strict();

export const TeamRoleAssignmentByTagRequest = TeamRoleAssignmentRequest
  .omit({ discord_user_ids: true })
  .extend({ action: z.literal("add") });
