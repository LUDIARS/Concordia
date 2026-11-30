export default {
  post(patch: NodeJS.ProcessEnv, env: NodeJS.ProcessEnv): boolean {
    const marker = env.CONCORDIA_SESSION_HOOK_CONFIG_INDEX;
    if (marker === undefined) return Object.keys(patch).length === 0;

    const count = Number(env.GIT_CONFIG_COUNT);
    const removed = Number(marker);
    const expected: NodeJS.ProcessEnv = { GIT_CONFIG_COUNT: String(count - 1) };
    for (const part of ["KEY", "VALUE"]) {
      const remaining = Array.from({ length: count - removed }, (_, offset) => env[`GIT_CONFIG_${part}_${removed + offset}`]);
      remaining.shift();
      remaining.forEach((value, index) => {
        expected[`GIT_CONFIG_${part}_${removed + index}`] = value;
      });
      expected[`GIT_CONFIG_${part}_${count - 1}`] = undefined;
    }
    for (const name of Object.keys(env)) {
      if (name.startsWith("CONCORDIA_SESSION_HOOK_")) expected[name] = undefined;
    }
    return Object.keys(patch).length === Object.keys(expected).length
      && Object.entries(expected).every(([name, value]) => Object.hasOwn(patch, name) && patch[name] === value);
  },
  postThrow(error: unknown, env: NodeJS.ProcessEnv): boolean {
    if (!(error instanceof Error) || env.CONCORDIA_SESSION_HOOK_CONFIG_INDEX === undefined) return false;
    const index = env.CONCORDIA_SESSION_HOOK_CONFIG_INDEX;
    const count = env.GIT_CONFIG_COUNT ?? "";
    if (!/^\d+$/.test(index) || !/^\d+$/.test(count)) return true;
    const size = Number(count);
    if (!Number.isSafeInteger(size) || Number(index) >= size) return true;
    if (env[`GIT_CONFIG_KEY_${Number(index)}`]?.toLowerCase() !== "core.hookspath") return true;
    for (let slot = 0; slot < size; slot++) {
      if (!env[`GIT_CONFIG_KEY_${slot}`] || env[`GIT_CONFIG_VALUE_${slot}`] === undefined) return true;
    }
    return false;
  },
};
