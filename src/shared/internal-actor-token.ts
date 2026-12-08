/**
 * 内部トークン: Concordia 自身の Bot の adapter (Discord・Slack。本体と chat-worker) だけが持つ秘密
 * (spec/feature/personal-contract-auto-stop.md「行為者の受け取り」)。
 *
 * Cc のローカル HTTP API は AI セッションからも呼べる。起動・回答・inject の要求に付く行為者
 * (`requester_*_user_id`・`actor_user_id`・`answerer`) と、`discord:` / `slack:` の出所は、Bot が gateway で
 * 確かめた人を表すので、このトークンを付けた要求からだけ受け取る。トークンが無い構成では行為者を受けない
 * (fail-closed)。
 *
 * 本体は env `CONCORDIA_INTERNAL_ACTOR_TOKEN` が無ければ、起動時に乱数のトークンを作り、受け口の照合と、同じプロセスの
 * Bot の adapter が送る要求の両方に使う (`resolveInternalActorToken`)。作った値はどこにも書き出さず、ログにも env にも
 * 出さない (Cc が起動する AI セッションは env を受け継ぐため)。env に値があるときはそれを使う。chat-worker を別の
 * プロセスで動かす構成では、本体と chat-worker に同じ値を与える。
 * env の値は起動時に 1 度だけ取り出し、env から消す (管理トークンと同じ)。送る側 (Bot の adapter) は
 * `internalActorHeaders()` を付ける。
 */

import { randomBytes } from "node:crypto";
import { secureValuesMatch } from "./secure-compare.js";

/** 内部トークンを与える env の名前。本体 (server) と chat-worker の両方に同じ値を与える。 */
export const INTERNAL_ACTOR_TOKEN_ENV = "CONCORDIA_INTERNAL_ACTOR_TOKEN";

/** 内部トークンを受けるヘッダー。 */
export const INTERNAL_ACTOR_TOKEN_HEADER = "x-concordia-internal-token";

/** env が無いときに本体が作るトークンのバイト数 (256 bit)。 */
export const GENERATED_INTERNAL_ACTOR_TOKEN_BYTES = 32;

/** 本体が使う内部トークンと、その出所。`generated` はこのプロセスだけが知る乱数。 */
export interface ResolvedInternalActorToken {
  token: string;
  source: "env" | "generated";
}

/**
 * env から内部トークンを読み、env から消す。空文字・空白だけは未設定。
 * Windows の env 名は大文字小文字を区別しないので、名前を正規化して全ての写しを消す。
 */
export function takeInternalActorTokenFromEnv(env: NodeJS.ProcessEnv = process.env): string | null {
  let token: string | null = null;
  for (const key of Object.keys(env)) {
    if (key.toUpperCase() !== INTERNAL_ACTOR_TOKEN_ENV) continue;
    const value = env[key]?.trim();
    if (value && token === null) token = value;
    delete env[key];
  }
  return token;
}

/**
 * 本体の内部トークンを決める。env に値があればそれを取り出して env から消し、無ければ乱数で作る。
 * 作った値は呼び出し元が手元に持つだけで、env にもログにも出さない。乱数は注入できる (テストの決定性)。
 */
export function resolveInternalActorToken(
  env: NodeJS.ProcessEnv = process.env,
  random: (size: number) => Buffer = randomBytes,
): ResolvedInternalActorToken {
  const fromEnv = takeInternalActorTokenFromEnv(env);
  if (fromEnv) return { token: fromEnv, source: "env" };
  return { token: random(GENERATED_INTERNAL_ACTOR_TOKEN_BYTES).toString("base64url"), source: "generated" };
}

/** 要求のヘッダーの値が、設定された内部トークンと一致するか。どちらかが無ければ false。 */
export function internalActorVerified(presented: string | null | undefined, configured: string | null | undefined): boolean {
  if (!configured || !presented) return false;
  return secureValuesMatch(configured, presented.trim());
}

let outboundToken: string | null = null;

/** Bot の adapter が Cc へ送る要求に付けるトークンを決める (プロセスの起動時に 1 度)。 */
export function setOutboundInternalActorToken(token: string | null): void {
  outboundToken = token;
}

/** Bot の adapter が Cc へ送る要求に付けるヘッダー。トークンが無ければ空。 */
export function internalActorHeaders(): Record<string, string> {
  return outboundToken ? { [INTERNAL_ACTOR_TOKEN_HEADER]: outboundToken } : {};
}

/**
 * chat-worker が起動時に出す警告。chat-worker は自分でトークンを作らない (本体の乱数とは一致しないため)。
 * env の値が無ければ、Bot の adapter の要求は本体の照合に落ち、Discord・Slack の行為者は断られる (fail-closed)。
 * 値があれば null (本体が同じ値を持つことは本体の起動ログで確かめる)。
 */
export function chatWorkerInternalActorTokenWarning(token: string | null): string | null {
  if (token) return null;
  return `${INTERNAL_ACTOR_TOKEN_ENV} is not set for chat-worker: the backend uses its own generated token, so Discord/Slack actors sent from this worker (launch, resume, answer) are refused (fail-closed). Give the backend and chat-worker the same ${INTERNAL_ACTOR_TOKEN_ENV}`;
}
