import { NotionWorkPages } from "./notion-work-pages.js";
import { discordSource, mayWrite, routeMerge, routePost, workProjects, type WorkActor, type WorkBinding, type WorkPost, type WorkProject } from "./project-work-actions.js";
import { workDestination, workPostDecision } from "./project-work-delivery.js";
import { WorkReceiptFile } from "./project-work-receipts.js";

const inflight = new Map<string, Promise<void>>();
function ordered(source: string, work: () => Promise<void>) {
  const prior = inflight.get(source) ?? Promise.resolve();
  const next = prior.catch(() => { /* The prior caller already receives its failure. */ }).then(work);
  inflight.set(source, next);
  return next.finally(() => { if (inflight.get(source) === next) inflight.delete(source); });
}

const providers = { notion: (credential: string, binding: WorkBinding) => new NotionWorkPages(credential, binding) };
function pages(project: WorkProject, binding: WorkBinding) {
  const key = project.repository.toUpperCase().replace(/[^A-Z0-9]/g, "_");
  const token = process.env["CC_NOTION_TOKEN_" + key];
  if (!token) throw new Error("missing Notion workflow credential");
  return providers[binding.provider](token, binding);
}

export async function dispatchWorkPost(post: WorkPost, resolveActor: () => Promise<WorkActor>) {
  const configPath = process.env.CC_PROJECT_WORK_ACTIONS;
  if (!configPath) return;
  const route = routePost(workProjects(), post);
  if (!route) return;
  const source = discordSource(route.binding, post.id);
  await ordered(source, async () => {
    const file = new WorkReceiptFile(configPath, source);
    const receipt = await file.read();
    const destination = workDestination(route.project, route.binding);
    if (workPostDecision(receipt, destination, post.revision) === "skip") return;
    if (!mayWrite(route.binding, await resolveActor())) return;
    const target = pages(route.project, route.binding);
    const existing = await target.find(source);
    if (!existing && receipt) throw new Error("reserved Notion work page is missing; reconcile by Source");
    const pending = { destination, revision: post.revision, delivered: false };
    if (receipt) await file.replace(pending);
    else await file.reserve(pending);
    await target.save(source, route.text, existing);
    await file.replace({ ...pending, delivered: true });
  });
}

export async function dispatchWorkMerge(repository: string, base: string, head: string) {
  const configPath = process.env.CC_PROJECT_WORK_ACTIONS;
  if (!configPath) return;
  for (const route of routeMerge(workProjects(), repository, base, head)) {
    await ordered(route.source, async () => {
      const receipt = await new WorkReceiptFile(configPath, route.source).read();
      if (receipt && receipt !== "legacy" && receipt.destination !== workDestination(route.project, route.binding)) return;
      const target = pages(route.project, route.binding);
      const page = await target.find(route.source);
      if (page) await target.complete(page, route.binding.done!);
    });
  }
}
