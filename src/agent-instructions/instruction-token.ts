/**
 * 指令ブリッジの公開経由の鍵の判定 (spec/feature/agent-instructions-bridge.md CC-INST-INV-06)。
 *
 * 公開経由の Muse 用の口 (poll / ack / result) は、 専用の鍵 (`agent_instructions.intake_token`) を
 * ヘッダー `x-excubitor-token` (無ければ `Authorization`) で 1 本だけ受ける (Muse のコネクタは 1 要求に秘密 1 つまでのため)。
 * Authorization で届くのは CF Access のサービストークンの JSON 1 行で、 Cc はそれと同じ値を鍵として確かめる。
 * 比較は定数時間で、 長さが違っても早く返らない (両辺を SHA-256 にしてから比べる)。
 * 鍵が未設定、 または保存されているのに読めない (secret-box の鍵の入れ替え等) ときは全て断る。
 *
 * @implements spec/feature/agent-instructions-bridge.md — 公開経由の鍵
 */

import { createHash, timingSafeEqual } from "node:crypto";
import { contract } from '../harness/reliability/ontime-runtime.js'; /* augur-inject:import:483aac96 */
import augurContract_21a09444 from './instruction-token.contract.js'; /* augur-inject:contract-predicate:61fb138c */

/** 公開経由の鍵の設定キー (schema_meta、 secret-box で暗号化)。 */
export const INSTRUCTION_INTAKE_TOKEN_SETTING = "agent_instructions.intake_token";

/** 鍵を受けるヘッダー。 cc-playtest と同じ名前。 */
export const INSTRUCTION_TOKEN_HEADER = "x-excubitor-token";

/**
 * 鍵を受ける 2 番目のヘッダー。 Cloudflare Access のサービストークンを単一ヘッダーで通すとき
 * (read_service_tokens_from_header) はヘッダー名に Authorization しか使えないので、 同じ値をここでも受ける。
 * 値は加工しない (`Bearer ` も剥がさない)。
 */
export const INSTRUCTION_AUTHORIZATION_HEADER = "authorization";

/**
 * 判定に使う鍵の候補を 1 つだけ選ぶ。 `x-excubitor-token` があればそれだけで判定し (曖昧さを避ける)、
 * 無いときだけ `Authorization` を使う。 どちらも前後の空白だけ落とす。
 */
export function pickPresentedInstructionToken(header: (name: string) => string | undefined | null): string | undefined {
  const primary = header(INSTRUCTION_TOKEN_HEADER)?.trim();
  if (primary) return primary;
  return header(INSTRUCTION_AUTHORIZATION_HEADER)?.trim() || undefined;
}
// @ts-expect-error augur-inject
pickPresentedInstructionToken = contract(pickPresentedInstructionToken, { ...augurContract_21a09444, contractId: 'inst-auth-C-1', mode: 'observe', sample: 1, where: 'src/agent-instructions/instruction-token.ts:32', rule: 'contract-wrap', id: '21a09444' }); /* augur-inject:contract-wrap:21a09444 */

/** 鍵の状態。 値そのものは判定の外へ出さない。 */
export type InstructionIntakeToken =
  | { kind: "unset" }
  | { kind: "set"; value: string }
  | { kind: "unreadable" };

export type InstructionTokenDecision =
  | { allowed: true }
  | { allowed: false; reason: "unset" | "unreadable" | "missing" | "mismatch" };

function sha256(value: string): Buffer {
  return createHash("sha256").update(value, "utf8").digest();
}

/** 公開経由の要求が持ってきた鍵を判定する。 */
export function decideInstructionToken(presented: string | undefined, token: InstructionIntakeToken): InstructionTokenDecision {
  if (token.kind === "unset") return { allowed: false, reason: "unset" };
  if (token.kind === "unreadable") return { allowed: false, reason: "unreadable" };
  if (presented === undefined || presented === "") return { allowed: false, reason: "missing" };
  return timingSafeEqual(sha256(presented), sha256(token.value)) ? { allowed: true } : { allowed: false, reason: "mismatch" };
}

/** 設定の読み出し (store.get) を鍵の状態へ写す。 空文字は未設定、 読み出しの失敗は「読めない」。 */
export function readInstructionIntakeToken(read: () => string | null): InstructionIntakeToken {
  let value: string | null;
  try {
    value = read();
  } catch {
    return { kind: "unreadable" };
  }
  return value === null || value === "" ? { kind: "unset" } : { kind: "set", value };
}

/**
 * 宛先別鍵 (CC-INST-INV-13)。共用鍵 1 本では、鍵を持つ者が `agent` を名乗るだけで
 * 他の宛先の指令を読めてしまう。宛先ごとに別の鍵を設定すると、その鍵は
 * 束縛された宛先の poll / ack / result / desk-requests にしか使えない。
 *
 * 移行 (後方互換): 共用鍵 (`agent_instructions.intake_token`) は従来どおり全宛先で通る。
 * 宛先別鍵を配り終えたら共用鍵を消すか、`agent_instructions.require_bound_token` を
 * 有効にして共用鍵を拒否する。どちらもしていない間は束縛は任意 (opt-in)。
 */
export function instructionIntakeTokenSettingForAgent(agent: string): string {
  return `agent_instructions.intake_token.${agent}`;
}

/** 共用鍵を拒否し、宛先別鍵だけを受ける設定キー (schema_meta、"1" で有効)。 */
export const INSTRUCTION_REQUIRE_BOUND_TOKEN_SETTING = "agent_instructions.require_bound_token";

export interface BoundInstructionToken {
  agent: string;
  token: InstructionIntakeToken;
}

export type BoundInstructionTokenDecision =
  | { allowed: true; boundAgent: string | null }
  | { allowed: false; reason: "unset" | "unreadable" | "missing" | "mismatch" | "bound_required" };

/**
 * 提示された鍵を、宛先別鍵 (束縛あり) → 共用鍵 (束縛なし) の順で判定する。
 * 候補は全て定数時間比較し、一致した宛先を返す。呼び出し側は名乗った agent と
 * boundAgent が一致しない要求を拒否すること (boundAgent が null の共用鍵は移行期のみ)。
 */
export function decideBoundInstructionToken(
  presented: string | undefined,
  bound: readonly BoundInstructionToken[],
  legacy: InstructionIntakeToken,
  requireBound: boolean,
): BoundInstructionTokenDecision {
  if (presented === undefined || presented === "") return { allowed: false, reason: "missing" };
  const presentedHash = sha256(presented);
  let anySet = false;
  let anyUnreadable = false;
  for (const candidate of bound) {
    if (candidate.token.kind === "unreadable") { anyUnreadable = true; continue; }
    if (candidate.token.kind !== "set") continue;
    anySet = true;
    if (timingSafeEqual(presentedHash, sha256(candidate.token.value))) {
      return { allowed: true, boundAgent: candidate.agent };
    }
  }
  if (legacy.kind === "set") {
    anySet = true;
    if (timingSafeEqual(presentedHash, sha256(legacy.value))) {
      return requireBound
        ? { allowed: false, reason: "bound_required" }
        : { allowed: true, boundAgent: null };
    }
  } else if (legacy.kind === "unreadable") {
    anyUnreadable = true;
  }
  if (!anySet) return { allowed: false, reason: anyUnreadable ? "unreadable" : "unset" };
  return { allowed: false, reason: "mismatch" };
}
