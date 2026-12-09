import type { Guild } from "discord.js";
import type { DiscordSessionChannelsRepo } from "../db/discord-repo.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import { eventBus, type ConcordiaEvent } from "../events.js";
import { readSessionWorkPhase } from "../work/session-work-phase.js";
import { fetchForumSessionThread } from "./forum-session.js";
import { withForumWorkPhase } from "./forum-title.js";
import type { Awaitable } from "../shared/awaitable.js";

const RECONCILE_MS = 60_000;
const PHASE_EVENTS = new Set(["work_phase_changed", "branch_changed", "lictor.active_repo.changed", "task_update", "title_renamed"]);

function affectedSession(event: ConcordiaEvent): string | null {
  if (event.type === "session.started" || event.type === "session.task_changed") return event.session_id;
  return event.type === "session.event" && PHASE_EVENTS.has(event.kind) ? event.session_id : null;
}

/** Projects persisted phase onto existing names; never changes business state or locked summaries. */
export function startForumPhaseTitleSync(deps: {
  guild: Guild;
  channels: Pick<DiscordSessionChannelsRepo, "findBySessionId" | "listActive">;
  sessions: Pick<SessionsRepo, "findSession">;
  ownsSession: (sessionId: string) => Awaitable<boolean>;
  log: { warn: (message: string) => void };
}): { refresh(sessionId: string): Promise<void>; reconcile(): Promise<void>; stop(): void } {
  let stopped = false;
  let running: Promise<void> | null = null;
  const pending = new Set<string>();
  const eligible = async (id: string): Promise<boolean> => {
    const channel = await deps.channels.findBySessionId(id);
    // Reject inactive surfaces before ownership/consultation lookups. Those lookups
    // read several repositories and must not scale with retained session history.
    return channel?.channel_kind === "thread" && channel.status === "active"
      && (await deps.sessions.findSession(id))?.status === "active" && await deps.ownsSession(id);
  };
  const drain = (): Promise<void> => {
    if (running) return running;
    // Defer execution until running is assigned, including an empty initial scan.
    running = Promise.resolve().then(async () => {
      while (!stopped && pending.size > 0) {
        const id = pending.values().next().value!;
        pending.delete(id);
        try {
          if (!await eligible(id)) continue;
          const channelId = (await deps.channels.findBySessionId(id))!.channel_id;
          const thread = await fetchForumSessionThread(deps.guild, channelId);
          if (stopped || !thread || thread.archived || !await eligible(id)
            || (await deps.channels.findBySessionId(id))?.channel_id !== channelId) continue;
          // Read the latest scoped phase after the asynchronous fetch, never the event payload.
          const session = (await deps.sessions.findSession(id))!;
          const name = withForumWorkPhase(thread.name, readSessionWorkPhase(session).phase);
          if (name !== thread.name) await thread.setName(name, "Concordia work phase updated");
        } catch {
          // Do not record delivery success. The periodic pass retries from current state.
          deps.log.warn("session-forum: work phase title update failed; retry on reconciliation");
        }
      }
    }).finally(() => { running = null; });
    return running;
  };
  const refresh = async (id: string): Promise<void> => {
    if (stopped || !await eligible(id)) return Promise.resolve();
    pending.add(id);
    return drain();
  };
  const reconcile = async (): Promise<void> => {
    if (stopped) return Promise.resolve();
    // The repository keeps this list within the current Bot's scope. Recheck
    // eligibility here and after fetch so closure/rebinding cannot revive a thread.
    for (const row of await deps.channels.listActive()) {
      if (await eligible(row.session_id)) pending.add(row.session_id);
    }
    return drain();
  };
  const unsubscribe = eventBus.subscribe((event) => {
    const id = affectedSession(event);
    if (id) void refresh(id);
  });
  const timer = setInterval(() => { void reconcile(); }, RECONCILE_MS);
  timer.unref?.();
  void reconcile();
  return { refresh, reconcile, stop: () => {
    stopped = true;
    clearInterval(timer);
    unsubscribe();
    pending.clear();
  } };
}
