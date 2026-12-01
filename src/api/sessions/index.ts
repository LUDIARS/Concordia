import { Hono } from "hono";
import type { SessionsApiDeps } from "./deps.js";
import { registerLifecycleRoutes } from "./lifecycle.js";
import { registerEventsRoutes } from "./events.js";
import { registerQaRoutes } from "./qa.js";
import { registerRelayRoutes } from "./relay.js";
import { registerTitleGoalRoutes } from "./title-goal.js";
import { registerEndRoutes } from "./end.js";
import { registerSkillRoutes } from "./skills.js";
import { registerMessagesRoutes } from "./messages.js";
import { registerContractRoutes } from "./contract.js";
import { registerEscalationRoutes } from "./escalation.js";
import { registerStartupPolicyCheck } from "./startup-policy-check.js";
import { registerWorkPhaseRoutes } from "./work-phase.js";
import { registerTaskLinksRoutes } from "./task-links.js";
import { registerHumanWaitRoutes } from "./human-wait.js";
import { registerWorkingTargetsRoutes } from "./working-targets.js";
import { registerRepoAgentRoutes } from "./repo-agents.js";
import { createLaunchBriefRuntime } from "./launch-brief-runtime.js";

export type { SessionsApiDeps } from "./deps.js";

export function sessionsRouter(input: SessionsApiDeps): Hono {
  const app = new Hono();
  // 登録 (監視の開始) と event 受信 (喪失の通知) は同じ監視を見る。
  const deps: SessionsApiDeps = { ...input, launchBrief: input.launchBrief ?? createLaunchBriefRuntime(input) };
  registerLifecycleRoutes(app, deps);
  registerWorkPhaseRoutes(app, deps);
  registerTaskLinksRoutes(app, deps);
  registerHumanWaitRoutes(app, deps);
  registerWorkingTargetsRoutes(app, deps);
  registerStartupPolicyCheck(app, deps);
  registerEventsRoutes(app, deps);
  registerQaRoutes(app, deps);
  registerRelayRoutes(app, deps);
  registerTitleGoalRoutes(app, deps);
  registerEndRoutes(app, deps);
  registerRepoAgentRoutes(app, deps);
  registerSkillRoutes(app, deps);
  registerMessagesRoutes(app, deps);
  registerContractRoutes(app, deps);
  registerEscalationRoutes(app, deps);
  return app;
}
