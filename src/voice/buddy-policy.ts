import { z } from "zod";
import { deskBodyProblem } from "../desk/desk-request-policy.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:1aa4114d */
import augurContract_e453e910 from './buddy-policy.contract.js'; /* augur-inject:contract-predicate:9bb63c98 */

const Spoken = z.string().trim().min(1);
const Reply = z.discriminatedUnion("action", [
  z.object({ say: Spoken, action: z.literal("none") }).strict(),
  z.object({ say: Spoken, action: z.literal("cancel") }).strict(),
  z.object({
    say: Spoken,
    action: z.literal("propose_request"),
    request: z.object({
      body: z.string().trim().refine(value => !deskBodyProblem(value)),
      project: z.string().trim().min(1).max(100).optional(),
    }).strict(),
  }).strict(),
]);

export type BuddyReply = z.infer<typeof Reply>;
export type VoiceRequest = Extract<BuddyReply, { action: "propose_request" }>["request"];

export function shortenSpeech(text: string, max = 120): string {
  return Array.from(text).slice(0, max).join("");
}

export function parseBuddyReply(output: string): BuddyReply | null {
  try {
    const result = Reply.safeParse(JSON.parse(output));
    return result.success ? { ...result.data, say: shortenSpeech(result.data.say) } : null;
  } catch {
    return null; // LLM output isn't trusted and must never appear in logs.
  }
}
// @ts-expect-error augur-inject
parseBuddyReply = contract(parseBuddyReply, { ...augurContract_e453e910, contractId: 'voice-buddy-C-803', mode: 'observe', sample: 1, where: 'src/voice/buddy-policy.ts:25', rule: 'contract-wrap', id: 'e453e910' }); /* augur-inject:contract-wrap:e453e910 */
