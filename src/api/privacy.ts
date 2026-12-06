/**
 * /v1/privacy — 人単位で個人データを書き出す・消す API (spec/data/log-retention.md §4)。
 *
 *   GET    /v1/privacy/people/:platform/:userId   その人の発言と、その人についての行を書き出す
 *   DELETE /v1/privacy/people/:platform/:userId   その人の発言の本文と ID、 その人についての行を消す
 *
 * platform は discord / slack / github (github は Issue 連携の観測名簿だけ)。
 *
 * 行為者の確認: 書き出し (GET) も削除 (DELETE) も、 管理トークン (ヘッダー x-concordia-admin-token、
 * Cc の env CONCORDIA_ADMIN_TOKEN) が一致した要求だけを通す (src/api/admin-actor-guard.ts)。 書き出しは
 * 個人データそのものなので、 読み出しも更新と同じ確認にする。 Cc 側が未設定なら誰も使えない (fail-closed)。
 * 本人からの求めを受けた管理者が、本人確認をしたうえで実行する運用とする (Discord 上の誰でも
 * 呼べる入口は作らない)。消すときは `confirm` に対象の user ID を重ねて渡す (取り違えの防止)。
 *
 * 削除の応答には、 削除が届かない保管庫と消えるまでの最長日数 (`not_covered`) を載せる。
 * 書き出しには管理者の書いたメモ (名簿の note・依頼者メモ) も入るので、 本人へ渡す前に管理者が
 * 中身を確かめる (spec/data/log-retention.md §4.2)。
 *
 * 応答は書き出し本体か件数だけで、ログへは件数と platform だけを出す (ID・本文は出さない)。
 */

import { Hono, type MiddlewareHandler } from "hono";
import { z } from "zod";

import { isPersonId, type PersonalDataRepo } from "../db/personal-data-repo.js";
import type { NotCoveredStore } from "../retention/not-covered.js";
import { eventBus } from "../events.js";
import { createChildLogger } from "../shared/logger.js";

const log = createChildLogger("privacy-api");

const PlatformSchema = z.enum(["discord", "slack", "github"]);
const EraseSchema = z.object({ confirm: z.string().min(1).max(64) });

export interface PrivacyApiDeps {
  repo: Pick<PersonalDataRepo, "exportPerson" | "erasePerson">;
  /** 管理トークンの確認 (adminActorGuard)。 GET・DELETE の両方の前に置く。 必須 (渡し忘れで素通しにしない)。 */
  authorize: MiddlewareHandler;
  /** 削除が届かない保管庫と、 消えるまでの最長日数。 */
  notCovered: () => readonly NotCoveredStore[];
}

export function privacyRouter(deps: PrivacyApiDeps): Hono {
  const app = new Hono();
  app.use("*", deps.authorize);

  app.get("/people/:platform/:userId", (c) => {
    const platform = PlatformSchema.safeParse(c.req.param("platform"));
    if (!platform.success) return c.json({ error: "invalid_platform" }, 400);
    const userId = c.req.param("userId");
    if (!isPersonId(platform.data, userId)) return c.json({ error: "invalid_user_id" }, 400);
    const exported = deps.repo.exportPerson(platform.data, userId);
    log.info({ platform: platform.data }, "personal data exported");
    return c.json(exported);
  });

  app.delete("/people/:platform/:userId", async (c) => {
    const platform = PlatformSchema.safeParse(c.req.param("platform"));
    if (!platform.success) return c.json({ error: "invalid_platform" }, 400);
    const userId = c.req.param("userId");
    if (!isPersonId(platform.data, userId)) return c.json({ error: "invalid_user_id" }, 400);
    const body = EraseSchema.safeParse(await c.req.json().catch(() => null));
    if (!body.success || body.data.confirm !== userId) {
      return c.json({ error: "confirm_mismatch", detail: "body.confirm must repeat the user id" }, 400);
    }
    const counts = deps.repo.erasePerson(platform.data, userId);
    log.info({ platform: platform.data, ...counts }, "personal data erased");
    // 名簿の行が消えたら役職の判定が変わる。/v1/staff の削除と同じ通知を出す。
    if (counts.staff_members > 0 && platform.data !== "github") {
      eventBus.emit({ type: "staff.access_changed", platform: platform.data, ts: Math.floor(Date.now() / 1000) });
    }
    return c.json({ ok: true, counts, not_covered: deps.notCovered() });
  });

  return app;
}
