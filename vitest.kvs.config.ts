import { configDefaults, defineConfig } from "vitest/config";

/**
 * 本物の KVS で回すテスト (*.kvs.test.ts) だけの実行 (spec/feature/kvs-signals.md)。
 *
 * TEST_KVS_URL (garnet-test か CI の Redis の URL) が要る。 無ければ各ファイルの beforeAll で落ちる (飛ばさない)。
 * いつもの実行 (vitest.config.ts) はこれらを読まない。 Augur では `kvs` の bus で回す (.augur/tests.config.json)。
 */
export default defineConfig({
  test: {
    include: ["src/**/*.kvs.test.ts", "tests/**/*.kvs.test.ts"],
    exclude: [...configDefaults.exclude],
    env: {
      CONCORDIA_DISABLE_CLAUDE: "1",
      NODE_ENV: "test",
    },
    setupFiles: ["./tests/helpers/setup.ts"],
    pool: "threads",
    isolate: false,
    poolOptions: {
      threads: {
        singleThread: true,
      },
    },
    hookTimeout: 60_000,
    testTimeout: 30_000,
  },
});
