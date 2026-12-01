import { launchArgumentEnv } from "./launch-brief/launch-argument.js";
import type { SpawnProvider } from "./spawner.js";

/**
 * 通常 spawn の初期入力を、対話の寿命を変えずに配送するための実行契約。
 * Lictor は prompt file だけだと Codex を一回実行にするため、既存の PTY 対話経路を
 * 明示する。真の delegation launcher からは呼ばない。
 *
 * claude には同じファイルを起動引数でも渡す (spec/feature/launch-brief-delivery.md §1)。
 * ツールを閉じ込めた起動は `launchArgument: false` で打鍵経路のままにする。
 */
export function interactiveSpawnEnvironment(
  provider: SpawnProvider,
  promptFilePath: string | null,
  options: { launchArgument?: boolean } = {},
): Record<string, string> {
  return {
    ...(promptFilePath ? { CONCORDIA_DELEGATION_PROMPT_FILE: promptFilePath } : {}),
    ...(options.launchArgument === false ? {} : launchArgumentEnv(provider, promptFilePath)),
    ...(provider === "codex" ? { LICTOR_CODEX_TRANSPORT: "legacy" } : {}),
  };
}
