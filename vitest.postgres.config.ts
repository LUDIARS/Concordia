import { configDefaults, defineConfig } from "vitest/config";

/**
 * Postgres で回すテスト (*.pg.test.ts) だけの実行 (spec/design/db-port.md §15.8)。
 *
 * TEST_DATABASE_URL (pg-test か CI の Postgres の管理用の URL) が要る。 無ければ各ファイルの beforeAll で落ちる
 * (飛ばさない)。 いつもの実行 (vitest.config.ts) はこれらを読まない。 Augur では `db` の bus で回す
 * (.augur/tests.config.json)。
 */
export default defineConfig({
  test: {
    include: ["src/**/*.pg.test.ts", "tests/**/*.pg.test.ts"],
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
    // 雛形の DB を作るのに baseline を全部当てるので、 既定の 5 秒では足りないことがある。
    hookTimeout: 120_000,
    testTimeout: 60_000,
  },
});
