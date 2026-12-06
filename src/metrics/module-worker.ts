/**
 * TypeScript のまま実行している (tsx) ときも、 ビルド済みの dist で動くときも、 同じ形で worker を起こす。
 *
 * tsx を `execArgv: ["--import", "tsx"]` で worker に入れても、 worker 内の `./x.js` → `./x.ts` の読み替えが効かず
 * ERR_MODULE_NOT_FOUND になる (tsx 4.23 で確認)。 source 実行のときは worker の入口を小さな bootstrap にし、
 * tsx の `tsImport` で本来の入口を読み込む。 `tsImport` で読んだ module からの import には tsx の解決が効く。
 * dist (`.js`) では入口をそのまま worker にする。
 */
import { Worker, type WorkerOptions } from "node:worker_threads";

/**
 * @param baseUrl 呼び出し元の `import.meta.url`。 `.ts` なら source 実行とみなす。
 * @param entryBasename 拡張子なしの入口 (例: `./stall-stack-worker`)。
 */
export function startModuleWorker(
  baseUrl: string,
  entryBasename: string,
  options: Omit<WorkerOptions, "eval">,
): Worker {
  const source = baseUrl.endsWith(".ts");
  if (!source) return new Worker(new URL(`${entryBasename}.js`, baseUrl), options);
  const entry = new URL(`${entryBasename}.ts`, baseUrl).href;
  const tsxApi = import.meta.resolve("tsx/esm/api");
  return new Worker(tsWorkerBootstrap(tsxApi, entry), { ...options, eval: true });
}

/** worker で評価する bootstrap の本文。 失敗は worker の error として親へ届く。 */
export function tsWorkerBootstrap(tsxApiUrl: string, entryUrl: string): string {
  return `import(${JSON.stringify(tsxApiUrl)}).then(({ tsImport }) => tsImport(${JSON.stringify(entryUrl)}, ${JSON.stringify(entryUrl)}));`;
}
