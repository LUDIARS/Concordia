// @spec ハーネス信頼性の実装境界
import type { SessionsRepo } from "../../db/sessions-repo.js";
import { readState, type ReliabilityState, type PromptSample } from "./state.js";

export class ReliabilityStore {
  constructor(private readonly sessions: SessionsRepo) {}

  async read(id: string): Promise<ReliabilityState> {
    const row = await this.sessions.findSession(id);
    if (!row) throw new Error("session not found");
    return readState(row.metadata ? JSON.parse(row.metadata) : {});
  }

  async update(id: string, change: (state: ReliabilityState) => void): Promise<ReliabilityState> {
    await this.sessions.updateMetadata(id, (metadata) => {
      const state = readState(metadata);
      change(state);
      return { ...metadata, harness_reliability: state };
    });
    return this.read(id);
  }

  /** On-demand history only, scoped to one recorded user, repository and team. */
  async history(id: string, since: number): Promise<PromptSample[]> {
    const session = await this.sessions.findSession(id);
    if (!session) return [];
    const latest = (await this.read(id)).samples.at(-1);
    if (!latest) return [];
    if (!latest.user_key) return (await this.read(id)).samples.filter((item) => item.user_label === latest.user_label && !item.user_key && item.at >= since).slice(-32);
    const sessions = await this.sessions.listSessions({ limit: 200, ...(session.repo_origin ? { repo_origin: session.repo_origin } : {}) });
    const scoped = sessions.filter((row) => row.team_id === session.team_id && (session.repo_origin ? row.repo_origin === session.repo_origin : row.repo_path === session.repo_path));
    const samples: PromptSample[] = [];
    for (const row of scoped) {
      samples.push(...(await this.read(row.id)).samples.filter((item) => item.user_key === latest.user_key && item.at >= since));
    }
    return samples.sort((a, b) => a.at - b.at).slice(-32);
  }
}
