import type { VoiceRequest } from "./buddy-policy.js";
import { confirmDecision, type ProposalPhase } from "./confirm-policy.js";
import type { VoicePorts } from "./ports.js";
import { voiceRequestKey } from "./voice-request-key.js";

export interface VoiceProposal extends VoiceRequest {
  id: string;
  confirm_at: number;
}

export interface ProposalAnswer {
  state: "submitted" | "cancelled" | "expired" | "unknown";
  request_id?: string;
  say: string;
}

interface Proposal {
  client: string;
  entry: VoiceProposal;
  phase: ProposalPhase;
  deadline: number;
  requestId?: string;
}

const waiting: ProposalAnswer = { state: "unknown", say: "依頼の受付を確かめています。" };
const expired: ProposalAnswer = { state: "expired", say: "提案の確認を終了しました。必要ならもう一度話してください。" };
const cancelled: ProposalAnswer = { state: "cancelled", say: "やめました。" };

function submitted(requestId: string): ProposalAnswer {
  return { state: "submitted", request_id: requestId, say: "受け付けました。" };
}

export class VoiceProposals {
  private readonly entries = new Map<string, Proposal>();

  constructor(private readonly ports: VoicePorts) {}

  add(client: string, id: string, request: VoiceRequest, confirmMs: number): VoiceProposal | null {
    this.prune();
    if (this.entries.has(id) || this.entries.size >= 512) return null;
    const confirm_at = this.ports.now() + confirmMs;
    const entry = { ...request, id, confirm_at };
    this.entries.set(id, { entry, client, phase: "pending", deadline: confirm_at + 120_000 });
    return entry;
  }

  cancel(client: string, id: string): ProposalAnswer {
    this.prune();
    const proposal = this.entries.get(id);
    if (!proposal || proposal.client !== client) return expired;
    if (proposal.phase === "submitting" || proposal.phase === "unknown") return waiting;
    if (proposal.requestId) return submitted(proposal.requestId);
    proposal.phase = "cancelled";
    return cancelled;
  }

  isPending(client: string, id: string): boolean {
    this.prune();
    const proposal = this.entries.get(id);
    return proposal?.client === client && proposal.phase === "pending";
  }

  async confirm(client: string, id: string, allowSubmit: boolean, busy: boolean): Promise<ProposalAnswer> {
    this.prune();
    const key = voiceRequestKey(id);
    if (!key) return expired;
    const proposal = this.entries.get(id);
    if (!proposal) return this.reconcile(key, expired);
    if (proposal.client !== client) return expired;
    const decision = confirmDecision(proposal.phase, this.ports.now(), proposal.entry.confirm_at);
    if (decision === "cancelled") return cancelled;
    if (proposal.requestId) return submitted(proposal.requestId);
    if (decision === "reconcile") return this.reconcile(key, waiting, proposal);
    if (!allowSubmit) return this.cancel(client, id);
    if (decision === "early" || busy) return { state: "unknown", say: "音声の確認を待っています。" };
    proposal.phase = "submitting";
    try {
      const outcome = await this.ports.submit(key, { body: proposal.entry.body, project: proposal.entry.project });
      if (outcome.kind === "accepted") return this.recordAccepted(proposal, outcome.id);
      proposal.phase = "cancelled";
      return { state: "cancelled", say: outcome.say };
    } catch {
      proposal.phase = "unknown";
      return this.reconcile(key, waiting, proposal);
    }
  }

  private async reconcile(key: string, fallback: ProposalAnswer, proposal?: Proposal): Promise<ProposalAnswer> {
    try {
      const id = await this.ports.findAccepted(key);
      if (!id) return fallback;
      return proposal ? this.recordAccepted(proposal, id) : submitted(id);
    } catch {
      return waiting; // A failed read also leaves the outcome unknown.
    }
  }

  private recordAccepted(proposal: Proposal, id: string): ProposalAnswer {
    proposal.requestId = id;
    proposal.phase = "submitted";
    return submitted(id);
  }

  private prune(): void {
    const now = this.ports.now();
    for (const [id, proposal] of this.entries) {
      if (proposal.phase !== "submitting" && proposal.deadline <= now) this.entries.delete(id);
    }
  }
}
