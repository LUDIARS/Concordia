import { currentDbPort } from "../db/index.js";
import { CostOneShotCallsRepo, type CostOneShotInput } from "../db/cost-one-shot-calls-repo.js";

/**
 * このプロセスで走らせたワンショットの呼び出しを記録する。 DB は非同期の口越しに書く
 * (spec/design/db-port.md)。 記録は呼ぶ側の経路に影響させないので、 待たずに投げて失敗は黙って捨てる。
 * 書き終わりを待ちたい所 (テストなど) は返り値の Promise を待てる (reject しない)。
 */
export function recordLocalOneShot(input: CostOneShotInput): Promise<void> {
  try {
    return new CostOneShotCallsRepo(currentDbPort()).insert(input).then(() => undefined, () => undefined);
  } catch {
    // Cost monitoring must not affect the caller path.
    return Promise.resolve();
  }
}
