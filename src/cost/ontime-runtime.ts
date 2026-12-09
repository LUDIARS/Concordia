/** @implements spec/feature/cost-observability.md — cost ドメインの observe 契約の実行口 */
/** Reuse the repository's observe-only contract runtime at this domain boundary. */
export { contract } from "../harness/reliability/ontime-runtime.js";
