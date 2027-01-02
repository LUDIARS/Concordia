/**
 * 適用済み migration の凍結台帳。
 *
 * `runMigrations` は schema_migrations の checksum と実装を突き合わせ、 食い違えば
 * 起動を止める。 これは正しい防御だが、 発火するのは「次に誰かが再起動したとき」で、
 * 編集した本人はその場では何も起きない — dist 常駐サービスなので時限爆弾になる
 * (2026-08-04 と 2026-08-08 に実際に Concordia が起動不能になった)。
 *
 * ここはその爆弾を「編集した時点」で鳴らすための凍結値。 テスト
 * (`migration-ledger.test.ts`) が実装から再計算した値と突き合わせるので、 適用済み
 * migration に手を入れた変更はレビューを通らない。
 *
 * 新しいテーブル / 列を足すときは、 既存エントリを触らず末尾に番号付き migration と
 * その凍結エントリを 1 件追加する。 既存エントリの値を書き換えて緑にするのは、
 * 本番 DB の台帳を手で直す作業とセットでしか正当化されない。
 */

import { createHash } from "node:crypto";
import type Database from "better-sqlite3";

export interface FrozenMigration {
  version: number;
  name: string;
  /** `migrationChecksum` が返す値。 本番 schema_migrations に保存されているものと同じ。 */
  checksum: string;
}

/**
 * 全 migration を適用した後のスキーマ指紋。
 *
 * checksum は version / name / source しか見ないため、 source 文字列を据え置いたまま
 * `up()` の SQL だけ書き換える編集を素通ししてしまう。 その場合起動は通るが、 DB の
 * 中身が「いつ作られたか」で変わり、 環境ごとにスキーマが割れる。
 *
 * 指紋は sqlite_master の実体から取る。 関数本文のハッシュにしないのは、 トランスパイラ
 * (tsx / esbuild / tsc) ごとに出力が変わって偽陽性で落ちるため — 実測で tsx と vitest が
 * 別の値を出した。 スキーマそのものならツールチェインに依存しない。
 */
export const SCHEMA_FINGERPRINT = "1343ef66ef36dcadd2e6354e6f42627c34a493b868ae2189bd02d4ee8d079303";

/**
 * 適用済み DB のスキーマ指紋。 sqlite_master を種別・名前で整列し、 空白を潰してから
 * 取る (SQLite は CREATE 文を原文のまま保存するため、 インデントの差で値が動かないように)。
 * 内部テーブル (sqlite_ 接頭辞) は SQLite の実装都合なので除く。
 */
export function schemaFingerprint(db: Database.Database): string {
  const rows = db.prepare(
    `SELECT type, name, COALESCE(sql, '') AS sql FROM sqlite_master
      WHERE name NOT LIKE 'sqlite_%' ORDER BY type, name`,
  ).all() as Array<{ type: string; name: string; sql: string }>;
  const canonical = rows
    .map((row) => `${row.type}\t${row.name}\t${row.sql.replace(/\s+/g, " ").trim()}`)
    .join("\n");
  return createHash("sha256").update(canonical, "utf8").digest("hex");
}

export const FROZEN_MIGRATIONS: readonly FrozenMigration[] = [
  {
    version: 41,
    name: "baseline-v41",
    checksum: "3c3b993588446d9884b382760255623d60b2e72ca8fefcef447e6ec29c673ccc",
  },
  {
    version: 42,
    name: "test-forum-pr-head-surfaces",
    checksum: "2507b4a1407ae5881227e844b84e976f604857699596a858357ce128544a05cf",
  },
  {
    version: 43,
    name: "federation-link-p1",
    checksum: "2cb9d79eb1b2aa7d2bb17c44c381233c1df5e011463c93726905ee90c393b16d",
  },
  {
    version: 44,
    name: "staff-roster-permissions",
    checksum: "bf15a44c1bed119073cc80ca673e204c13c4411fee172efb6f4165c9590c53e0",
  },
  {
    version: 45,
    name: "federation-site-departments-p2",
    checksum: "6b67afb544cdbb347121c33e0b6ea88b682f176663eb47ce7f54c52f01e0ec7f",
  },
  {
    version: 46,
    name: "federation-site-villa-pc",
    checksum: "905f3aa76750db50516ec34d2c79b2ce2fffad9f4312a1b47372a2d58d1504af",
  },
  {
    version: 47,
    name: "revisor-config",
    checksum: "e7579e2bbffea8901424044d3cfeeb6ba48e87e029581593c79bae9059e0eede",
  },
  {
    version: 48,
    name: "test-forum-content-hash-qa-run",
    checksum: "0ae0ec95c4fb5f7d485f5f209c8ce888dc9c61f5db9532cb953e6d92f2506e56",
  },
  {
    version: 49,
    name: "test-surface-controls",
    checksum: "af13c1ebf8e19bd3b51a7f6b4d8c04be5551da519a55ccdafe4641d02059e5c7",
  },
  {
    version: 50,
    name: "test-surface-spawn-target",
    checksum: "3b121fa0cf1977ddfc54611fe6297b32d8a62c1a710ae496c33b9b21d2f98ca2",
  },
  {
    version: 51,
    name: "test-surface-check-status",
    checksum: "d6dc149109d529008bb9fb111f1a1f2966a76ce395c3c152e0cffa669fad498f",
  },
  {
    version: 52,
    name: "inquiry-protocol",
    checksum: "3386bd9e0493ae8f1971ef782866b3035126b930f20f08c4723d4d106d13b9f5",
  },
  {
    version: 53,
    name: "session-message-layer-d1",
    checksum: "a85b862b50a48457e354dc17a22b89c2ac3be8dce0026b9366653ffaef395012",
  },
  {
    version: 54,
    name: "taskflow-runtime-state",
    checksum: "16315fdcf9cdc361483b5363cf06bdffd4624175383c18223098c583932e0f49",
  },
  {
    version: 55,
    name: "discord-pending-question-channel",
    checksum: "3e4bae16fb0d14d589351ad8c77667a96fca0701cfb8e5bb844042c79e6d59f6",
  },
  {
    version: 56,
    name: "director-script-flow",
    checksum: "9cb25ccfbcf6abf9834ff31ffe06d9b4c807dab0c15bab2d2fe122f8e8f5ee32",
  },
  {
    version: 57,
    name: "director-decision-audit-order",
    checksum: "100b59cd0f8b72d3c75dc1085ae60aa5c3c33f56d17820a332cf4704c80ca6b9",
  },
  {
    version: 58,
    name: "web-push-subscriptions",
    checksum: "a633983e652e3249ecf753a5c9bc6595ee15a78d698ba88a1d992c1d11cace3d",
  },
  {
    version: 59,
    name: "taskflow-inject-state-in-db",
    checksum: "5bbf12f6841e667623311c98193f91aaad2e4dc9abbdc610186c756b4354eafc",
  },
  {
    version: 60,
    name: "taskflow-runtime-state-constraints",
    checksum: "87a04bef30fe20a4a5e4ad796f1e6ca5517f1aa0a33e4cd34230e217d9da83f2",
  },
  {
    version: 61,
    name: "taskflow-task-state-slug",
    checksum: "638b74baa99ba52d4e37f7b06a580da92c302994f2f8e2cf1531d0d1b547463b",
  },
  {
    version: 62,
    name: "delegation-staged-injection",
    checksum: "adc375079f4653c155956df3ef62eb1ad35f6703c7c5f1f29f1edf933ab324ac",
  },
  {
    version: 63,
    name: "director-plan-version",
    checksum: "9370690504779925e8d7dc7b5d15314af1ae97a15d72c2a3863d16d154f1006c",
  },
  {
    version: 64,
    name: "director-case-session",
    checksum: "af60948ddba191ec778fc06d6a05f17238698fe5bba8262fece4c5576da51f5d",
  },
  {
    version: 65,
    name: "teams-core",
    checksum: "4f0ffac855008ea2d46cd666c9d43ef37c130e76fa164d847fdb096526ef320f",
  },
  {
    version: 66,
    name: "harness-rules-team-scope",
    checksum: "44d89501efe0df21d32fc4bf2b92f1d291dfcaf1bde38762f04edcd08140972d",
  },
  {
    version: 67,
    name: "team-audit-posts",
    checksum: "4634cf6a8af3ee524f659c0f6bf5b58610ea87a474f3a8c238ea2c9f14a8ffc0",
  },
  {
    version: 68,
    name: "director-ask-human-bundle",
    checksum: "89540fbccddd5cb5e45ca7cec695d68762f0af6ba045b73f9a6565e01992dde0",
  },
  {
    version: 69,
    name: "director-case-stall-ticks",
    checksum: "9a110f7ed1174b53ec8858e180773fa5eb4e4cddc8f39ca0f3a46651d34d2437",
  },
  {
    version: 70,
    name: "escalation-mode",
    checksum: "52598185c13158751b6aefc6a51bf60abf1f10df2e73cb1bf85f0d73a4cf242d",
  },
  {
    version: 71,
    name: "project-code-registry",
    checksum: "b3b64e6a11ffa6aeb315c4f84cd9eccace9a6d5e8f35df5a83083c79592259b9",
  },
  {
    version: 72,
    name: "cc-task-fallback",
    checksum: "ea5af6ab41ddd08f0b46cc293b746e65353435ff6c81e75b29b430dfc115cc95",
  },
  {
    version: 73,
    name: "delegation-sdk-safety-and-legacy-delete",
    checksum: "fc0a07e1021a33863cc586afea93751eed0dcea168c38d52e486ab34f21ca80a",
  },
  {
    version: 74,
    name: "team-suspend",
    checksum: "9a1183e296f90179f519b7fcc8538105afde5dcd6aaffb0b33738e5e0efedab3",
  },
  {
    version: 75,
    name: "delegation-template-overrides",
    checksum: "60f1302b132ae3aa504bc2a8374f583ac6710e407e2ff4fcfc790b29a1f5f14b",
  },
  {
    version: 76,
    name: "federation-site-platform",
    checksum: "c9d757af96c92a33957bc5236e6b867a56aabd895ac9a76ab2c4db7fdc48b070",
  },
  {
    version: 77,
    name: "subsidiary-taskflow-scope",
    checksum: "c5f61c3a8ed02793f77829acc7b7f15d9f5ecc8579b50c4499786772e0243021",
  },
  {
    version: 78,
    name: "subsidiary-teams",
    checksum: "51c7ec33ab9533857e9db0368ae3a6ac3182e92c34a1689728877d7e87ef8983",
  },
  {
    version: 79,
    name: "curiosity-walks",
    checksum: "a6b40404d6f0ee20711eb90fef19a9b628e1d6a3b8e39835c12f1d0b99741890",
  },
  {
    version: 80,
    name: "session-events-ts-index",
    checksum: "ce298cf91776e7dc771aa6ff27edb2a407d1b440146876840e0e4e694de0740c",
  },
  {
    version: 81,
    name: "subsidiary-projects",
    checksum: "9097d5555592d20a53f4abb2a6ef7c02fd3a79127e2893e8955f289017b54ddf",
  },
  {
    version: 82,
    name: "delegation-template-review-only",
    checksum: "787a1148cbdc132e076927eba1d5957c0b866423bfb557336c423ca7f36c14de",
  },
  {
    version: 83,
    name: "parttimer-chore-manual",
    checksum: "438b1fa67dc7cae048f1e9c4ca4522641e41558ea49651b6d51ebcec91b3ceb4",
  },
  {
    version: 84,
    name: "delegation-run-category",
    checksum: "53e1be57d9146b80e17a5cf255835490c1574cdf56cc555a8cc0a46f3de186a4",
  },
  {
    version: 85,
    name: "inbox-notice-state",
    checksum: "29d424e4f3752194b167949c06fd72b3529fc93d2d9a83adcdd8400a294f8bd1",
  },
  {
    version: 86,
    name: "inbox-item-state",
    checksum: "63f8cf1f3bc368d7f09a6cd103b475bb6b95659b67cfc263dde1b8ed477d514a",
  },
  {
    version: 87,
    name: "director-case-status-card",
    checksum: "c4a6036d1a002853a8b29d2b1f737d0d8a1c673e3ffef1ece575c70a7d6fcfc7",
  },
  {
    version: 88,
    name: "delegation-spawn-worktree-state",
    checksum: "5c3280de1e9030166888d653feb6df4c91eec8482cdeb4bcc1991443fa18bf95",
  },
  {
    version: 89,
    name: "github-issue-workflow",
    checksum: "6b21f8a37521c03b4fa386d6cea6bbba1e1f67a9522014b80f1783a58fec5c47",
  },
  {
    version: 90,
    name: "github-issue-run-author",
    checksum: "a89d805b536c57c3612196759340f450b14141dfdb5c1549c213951dbeb6d2c0",
  },
  {
    version: 91,
    name: "project-code-domain-review",
    checksum: "44fc42555a182f86aa27a6cdc543fb1d95aeb56e50f4516edf640e331f60a7a8",
  },
  {
    version: 92,
    name: "domain-review-posts",
    checksum: "d86b5ca88802d18ac41ae677594a2fd0d51bf910cb0aa5c93e1d70e51e6361f3",
  },
  {
    version: 93,
    name: "delegation-bundled-docs",
    checksum: "bc66eb248ebb722691a5d1bbf28628a05b2e6d6b2c945e6a815f02d6fd93a843",
  },
  {
    version: 94,
    name: "github-actor-roster",
    checksum: "e5ede6fc25ac392c832b29fcb828a02223bdfc7923994238e7124ca1865ee7f3",
  },
  {
    version: 95,
    name: "delegation-question-parent-first",
    checksum: "26b4b61eb5adfadd6b3b4b5e1009c4b97f9d7ddcec20d3794af8fd7f12d1d5a9",
  },
  {
    version: 96,
    name: "github-issue-body-recovery-correlation",
    checksum: "69e71ab47fa35fa78d8facb18d6b3a2cc9d1f7f4653ce15072ab2c22639f5a5e",
  },
  {
    version: 97,
    name: "project-implementation-policy",
    checksum: "48ffaf562b5e164e2a54c0764719009ec66fccdc88241387540ddbe83f375d87",
  },
  {
    version: 98,
    name: "pending-question-session-closure",
    checksum: "23fa4cdfc009908d7286e5119039c098ed33c5ae32da6444e05fd58217d7166b",
  },
  {
    version: 99,
    name: "project-code-acceptance-requirements",
    checksum: "67c4ca62bf4fdca5dbb28d5ec61d044edede1e9a2df7c6d7dc63430434f80028",
  },
  {
    version: 100,
    name: "project-code-deploy-notify",
    checksum: "bce6d89bb74a09fd88a886d83c27e0e2cb189564898345f82193ea348030258d",
  },
  {
    version: 101,
    name: "service-deployment-ledger",
    checksum: "9d356fcab1e51c465cef9ce68830b01154ed6d411e2512ad58347004f895ab14",
  },
  {
    version: 102,
    name: "ai-note-publication",
    checksum: "a368896af3ba72b2393606673d0332cd3f7e7340235a6da4437ca571aa9bf3b7",
  },
  {
    version: 103,
    name: "subsidiary-deploy-notify",
    checksum: "20850be49eb9061a37310ee640126856ca43c13826e1c1d348f730c1b2d7841b",
  },
  {
    version: 104,
    name: "release-notice-ledger",
    checksum: "4832fbc261d5b465f14b9710ab79756d2c73be21b41bcb13a19f509ccace046d",
  },
  {
    version: 105,
    name: "project-notice-ledger",
    checksum: "e7449c475d289c3847717ef05d70a46a0a1023205b6c9ecf74ea51242c9339a3",
  },
  {
    version: 106,
    name: "subsidiary-deploy-projects",
    checksum: "066fcad83448d72a0bc97dc34018d2d2fd6e68f220c2793b86bfa22567a39164",
  },
  {
    version: 107,
    name: "test-forum-report-receipts",
    checksum: "7f7dcbca5f4502167d6cec5a6ad326f7fd664ee858c225db5cbe471181548a45",
  },
  {
    version: 108,
    name: "project-notification-preferences",
    checksum: "626d7e0052fd3c4753a68e6580433686379e2198830819c7b268b54cd56f3e77",
  },
  {
    version: 109,
    name: "project-conflux-flow",
    checksum: "86c076c2108830dc10b3d57ae31cbfd410f47a75c09f3a5b94f66e4f3cc04ef3",
  },
  {
    version: 110,
    name: "taskflow-v3-actio-instructions",
    checksum: "82deafab75f9ba055b0312559eee575c2f80995eb9748bd19f3b23d5461e1a5c",
  },
  {
    version: 111,
    name: "domain-review-post-summary",
    checksum: "300d74fbfffe700665ff9c06dbe39c2310407e2618b4331ae9a07d7927c0a66e",
  },
  {
    version: 112,
    name: "major-inject-editor",
    checksum: "b0e3b1077a14e877a002823f85251d20dfc3fafbfa6a070168d48870e4284d5a",
  },
  {
    version: 113,
    name: "major-inject-history",
    checksum: "c0dddec34bef2c88cd322ddcf4b98656d6bab45388b7bf4db6c121063e3623bf",
  },
  {
    version: 114,
    name: "astra-with-sidecar",
    checksum: "6d91a742b7f485ad943252c59e6924a7514e811c490015c569f8ce51d557daaa",
  },
  {
    version: 115,
    name: "session-departments",
    checksum: "20174d0af092b022fbfa61895e749d850759064491169e63b5ca301a91bf23f9",
  },
  {
    version: 116,
    name: "consultation-intake",
    checksum: "081fe11595c595aaaefbd1f0e74596b0ba7bbcd55e699927d6ec8e473fd5f93d",
  },
  {
    version: 117,
    name: "private-consultations",
    checksum: "3304d14c6c53b9c2134fe3b3471c2e82e1554f581bb803a54ad7948e93e14a55",
  },
  {
    version: 118,
    name: "consultation-publications",
    checksum: "729b6d51aee89a9fb3bd90e7178b0366ab99188e74262804d18836b4d9117f0d",
  },
  {
    version: 119,
    name: "private-channels",
    checksum: "966c5a8afe5fb9b5392c077f105600f03e04bd2ac352f8b337bfc9c1bc4b0bd8",
  },
  {
    version: 120,
    name: "management-sidecar",
    checksum: "4829e5b64a36f6c401264d8dc71b209b5aab6ba7b4c2cf7a7c64cc9e998972ce",
  },
  {
    version: 121,
    name: "management-delivery",
    checksum: "eeacc6ec185111d52477b636d6dd22c0a98c91bd79376fac7da985fc26979b9d",
  },
  {
    version: 122,
    name: "private-consultation-closure",
    checksum: "81796507750515cfb835fc398d35797e3c7b06e15ef658f6549ee91a896f3283",
  },
  {
    version: 123,
    name: "usage-budgets",
    checksum: "812006ad6af8e4342d6fd6f90032f30aff62829a9d92f8cced404cce790fe9e1",
  },
  {
    version: 124,
    name: "usage-budget-role-multipliers",
    checksum: "3bae3e2615a2e0f012619e98842a31fb14845c451db6abc2ac70a681e630c2b7",
  },
  {
    version: 125,
    name: "usage-budget-discord-role-multipliers",
    checksum: "539e686c230ec0d28bcd36b3b20938c950ee710eb08906cfaf65436869d4bbe8",
  },
  {
    version: 126,
    name: "resident-sidecars-model-roles",
    checksum: "8dcd62253650fcc5651a8d8432716866cfe6e7ddd387bf41fdb86b0cd14f1102",
  },
  {
    version: 127,
    name: "subsidiary-session-cap",
    checksum: "5c24f3e5e21ffcbe76acdb1849622547765f6f8eda1ac9bd31112375b80519a7",
  },
  {
    version: 128,
    name: "delegation-sol-6-1",
    checksum: "2a4732a404e3a012ecf57a280f32e8fa481d3e982b04e3f380810552b7881b9a",
  },
  {
    version: 129,
    name: "personal-ai-budget",
    checksum: "b842981dd8e77f8d871782d94f8a840c7145d3ac79820a9984f3c45c86b43f42",
  },
  {
    version: 130,
    name: "bug-bounty-ledger",
    checksum: "50112124fb1809ac12943ab5f18deefd5e8276fc712e190950131211590bf375",
  },
  {
    version: 131,
    name: "provider-plan-approval-identity",
    checksum: "efec148460bdb51b92caf8dd8048bbaa5f30fe4c376769e934d7f1ce971a8549",
  },
  {
    version: 132,
    name: "transcript-time-sequence-index",
    checksum: "90279a0c5ceb22a3f1ae2290e890ae0588b231463ff11bc6c7ef1b0da5c23a7d",
  },
  {
    version: 133,
    name: "project-code-renames",
    checksum: "7ddd51d41864f22272612cb184ce81dd98ac72461d209208ff056b26f895f4e4",
  },
  {
    version: 134,
    name: "domain-review-note-deliveries",
    checksum: "486a5c1ecc9fca2b065083636ce9148b0675321299eb001d008abdcb01e8b1dc",
  },
  {
    version: 135,
    name: "bug-bounty-triage-to-close",
    checksum: "432a323335f4b00ea9c1cd3222f5f62465adc35c2faa10d4d09742eea9cf0650",
  },  {
    version: 136,
    name: "taskflow-actio-instructions-broaden",
    checksum: "709895b19054d6570ffa2bf743847f90380c05a29e53a27c0a67964e7729b37e",
  },
  {
    version: 137,
    name: "bug-bounty-events",
    checksum: "9a868888e08ae2859252f11cb07cfd0f874e8ca2308776989c9342e47cafdf17",
  },
  {
    version: 138,
    name: "patrol-chat-rules",
    checksum: "1642429cec91e35a03923df48218e071b01b3f838b54a76bd7584a72151cb27e",
  },
  {
    version: 139,
    name: "patrol-subsidiary-rules",
    checksum: "3c5663f09ec779b1b0eb496a95111dcc61a4ab2ac4e47aa963934bd1f3db90c7",
  },
  {
    version: 140,
    name: "package-update-ledger",
    checksum: "72adae1199ed8766bd7c3383f24ecf3ea0b2dbd246af1c6fa2a19f197d39eac2",
  },
  {
    version: 141,
    name: "patrol-learning",
    checksum: "2c77224a3b807171e84acc0004733a731bc55b7c591ad87edcd504c7e5c62c3b",
  },
  {
    version: 142,
    name: "chat-knowledge",
    checksum: "30d6a63ab0c6e23d484736e0f0eec0d71b7990e55177af41f92549aec0548a7e",
  },
  {
    version: 143,
    name: "notion-map",
    checksum: "57ee7def0af3803a403d11315c69a633278e6dd4e9d9ba0476876b76a1da1b2f",
  },
  {
    version: 144,
    name: "line-talk-links",
    checksum: "90159dfda04d2e88fb9a863a2fec39ceb4b404345f337f26693bc72dbf3553f4",
  },
  {
    version: 145,
    name: "delegation-category-defaults",
    checksum: "3f8ebd4807eff28370b3d9b05566c157eb10ad964066d07e35aac0a952fee86f",
  },
  {
    version: 146,
    name: "control-progress-board",
    checksum: "e6a049041b09460750bf9ba9f54e4a68be390382d068c89522076b768c269661",
  },
  {
    version: 147,
    name: "control-board-classification",
    checksum: "bcd653ceb77f66f90a23a26fccbd142a52f9796b0392c33ccd2277f2dddb118d",
  },
  {
    version: 148,
    name: "delegation-template-model-roles",
    checksum: "a0abedb26b17fc63e3a8694b11cd014b6ab806605713379760f7557760164ac8",
  },
  {
    version: 149,
    name: "delegation-template-call-name-roles",
    checksum: "9ec19881144d5fbdaa0c653065b400c433c43c5743e05536c43f56f8ef099ba4",
  },
  {
    version: 150,
    name: "agent-instructions",
    checksum: "2e61d1a4f33cf5c488fc70a28d3ca7b7941c4a712d8cf1f92baa074ed460b8e8",
  },
  {
    version: 151,
    name: "management-autonomy",
    checksum: "8a1a5df869d2f382dc0f95f1858aa1f8d7ae373f8896ea01dc85c30ae74aaf3b",
  },
  {
    version: 152,
    name: "conflux-integration",
    checksum: "65b55c56845c87ad5e89e9dfa676e5b268f750d43f75d9f2bec554e0c16814ee",
  },
  {
    version: 153,
    name: "gen5-merge-return",
    checksum: "d19ffdaad52434ba435070a524e19377e8aab6b1a331a9264904d65afd0c0f64",
  },
  {
    version: 154,
    name: "session-events-session-kind-index",
    checksum: "a1e1530c27de905f3b0fc6a165c4b744e9fd040c19d60c7296dcb219ea09844b",
  },
  {
    version: 155,
    name: "delegation-session-link-index",
    checksum: "c1d93fd3502b136f196d9731cbd0ba9176cac43fbc019de0ccdbdf0d499702d9",
  },
  {
    version: 156,
    name: "v5-desk-cards",
    checksum: "f0a65608a303ff4cbf9a38f19dcee51b0f7141756f0b9b897f3203948a553c2b",
  },
  {
    version: 157,
    name: "muse-playtest-relays",
    checksum: "b51089293c208fd5d12d27a48a69d0447d774964bb6ad0bcf1b9150f923b8651",
  },
  {
    version: 158,
    name: "control-cards-discard",
    checksum: "561d308ec6a0b63401892a83640a0d8ea02b764c37c882e84cb5099418d82e9a",
  },
  {
    version: 159,
    name: "cron-agent-job-evidence",
    checksum: "54099c4ea01e96c5ea6b7638dc331b05f11e37fd7203a5d6f110d5168a63ecbc",
  },
  {
    version: 160,
    name: "kaizen-cloud-dispatch",
    checksum: "f053dcc820c9947584def53bfa5ada6c2237fa9ad23a85d6b7dc824d1371ffea",
  },
  {
    version: 161,
    name: "control-card-human-action",
    checksum: "bfd1aabff9b2cd749d6e78a6237b5752db85cf3adc189632444905f98c361310",
  },
  {
    version: 162,
    name: "desk-actio-routing",
    checksum: "7069c9185ec2fd73a93bb1f5d42c26ac089074bdbadcf262279c9914f8dca457",
  },
  { version: 163, name: "team-discussion-messages", checksum: "4c264de18e84bc23643d1ed713b134c1c5b2e5866496590327a5c295f21c3238" },
  { version: 164, name: "team-discussion-facilitation", checksum: "7ff4c50b9576b91201a8c9c27526e197933169784eaaecabe24e258b40dfab12" },
  { version: 165, name: "team-discussion-attachments", checksum: "bd4419971a65a40d6687d33d01b7ec4bfd499909d71fa59f69de49305d7f3d71" },
  { version: 166, name: "team-role-assignment-audit", checksum: "bb9d9329ef18b03178a80b969e29143274ffac145f5f8c0b77904716ed3e8e9d" },
  { version: 167, name: "team-discussion-link-cache", checksum: "1fce11821ebf9ba11ccf67d30a524f813eee74d6da05c19a1c62a1c6ec8088e8" },
  { version: 168, name: "team-discussion-daily-notices", checksum: "209ccae287a869c1bb21dbffc281b6ec6420b2e0c1fae0d27ae24d37f8089d64" },
  { version: 169, name: "team-discussion-answer-receipts", checksum: "4290c1432c1d7dd944dd4d5b5802c87be847da415b74d5b44815389f7109c9e3" },
  { version: 170, name: "powershell-command-audit", checksum: "2ebc553c13a329fabeb1878bf5303f5a3b57c0140f19cb8c57da6907aa515df1" },
  { version: 171, name: "requester-skill-assessment", checksum: "7436e622e8c1c5b0d9c6afb745285577e90fa72857f84966653a9fce7b988eb8" },
  { version: 172, name: "hideout-channels", checksum: "4045ab12712c9bbcc8f6539d6d9803f188d40e7f59edb08a13c33bd1ee55857c" },
  { version: 173, name: "profile-data-purge", checksum: "86c5a504813da3ae942033c1185f6c05641b1b6419ecb5feab0f87ffdb5f198f" },
  { version: 174, name: "consult-intake-control", checksum: "cb7ecfcce58a367c2ab07870f32388fce88893e6b73d55f9c403bd9aabe094a2" },
  { version: 175, name: "org-key-budget", checksum: "03bf029b54a02171fa2d98162fd096135e7ea13edbde28aa04ce9226701f4948" },
  { version: 176, name: "consult-requester-block-marks", checksum: "51c241b9a008575c10165aef207f3e0bc49c01cd3e68735e4985d0ac3afd06a5" },
  { version: 180, name: "retire-legacy-budgets", checksum: "26d899b90d09ce73c420a3669557cdab2cf6a1896410d772ea7c7654e2fdb66a" },
  { version: 181, name: "first-use-tables", checksum: "e7040d47c9c8a89aceed0c05f866a29857e290152dc503e2f671086fa2e035cd" },
  { version: 182, name: "team-goal-announcements", checksum: "ebbc43ae66001e9358b841949fcabfd52080f07916b68a3522872e647cdb7655" },
  { version: 183, name: "auto-loop-regressions", checksum: "de33199a95b0b2b2dffb0b64766c11263dae851360398424903b48ddf4d099d8" },
  { version: 184, name: "actio-checksheet", checksum: "fbcaa31ede278da9faa22fe1784a762a20fefd835685d26df0c8d47dda88589a" },
  { version: 185, name: "gen5-jobs", checksum: "17ec4578160737cb7f3931786ef62736afffeb9ce4278775f8379c245292f6d5" },
  { version: 186, name: "gen5-jobs-implement", checksum: "036130002dec9b1e022ef00b2886c5c1f37b0bfa94e92d4bc725fa80c415e4d5" },
  { version: 187, name: "owner-tickets", checksum: "c248337911e27f5c1d3e77126354dde6c7f64ea1fbb9abe4f3ed7a13a5f007b7" },
  { version: 188, name: "launch-proposals", checksum: "f8ff0a5216e57556e6731361ddf4d318253b2e1b52f281314f25498b2b99af4b" },
  { version: 189, name: "owner-widget-entry", checksum: "1f0addbec3c8cc3a07450fd85f7ebe2fa5bc631865864a715223f391427e561c" },
  { version: 190, name: "launch-proposals-site-target", checksum: "f345075282a98bed08e1362d06c6bcff2ae3f3083baa0d9cc72da29fb7030536" },
  { version: 192, name: "federation-preservation", checksum: "c1e9ba64b6130cc95b038ea3d1c789d00489b672551b8244072f5b5240be2598" },
];
