import { LEGACY_TEST_INSTRUCTION, SCOPED_TEST_INSTRUCTION } from "./seed-codex-test-policy.contract.js";

export default {
  post(result: string | null, callName: string, currentPrompt: string, plannedPrompt: string): boolean {
    if (!["sol", "luna", "luna-xhigh"].includes(callName)) return result === null;
    const lines = currentPrompt.split("\n");
    const replacesOnlyOldLine = lines.includes(LEGACY_TEST_INSTRUCTION)
      && lines.map((line) => line === LEGACY_TEST_INSTRUCTION ? SCOPED_TEST_INSTRUCTION : line).join("\n") === plannedPrompt;
    return result === (replacesOnlyOldLine ? plannedPrompt : null);
  },
};
