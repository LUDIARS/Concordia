/**
 * /v1/privacy — 人単位で個人データを書き出す・消す API (spec/data/log-retention.md §4)。
 *
 *   GET    /v1/privacy/people/:platform/:userId   その人の発言と、その人についての行を書き出す
 *   DELETE /v1/privacy/people/:platform/:userId   その人の発言の本文と ID、 その人についての行を消す
 *
 * platform は discord / slack / github / cernere (github は Issue 連携の観測名簿だけ。 cernere は Web の SSO の
 * user ID で、 クラウド実行の台帳 (AWS・Colab) の依頼者だけ)。 本体の DB とは別の保管庫 (観測・GLab の窓口・
 * クラウド実行の台帳) は src/retention/side-store-personal-data.ts が受け持つ (spec/data/log-retention.md §8.6)。
 *
 * 行為者の確認: 書き出し (GET) も削除 (DELETE) も、 管理トークン (ヘッダー x-concordia-admin-token、
 * Cc の env CONCORDIA_ADMIN_TOKEN) が一致した要求だけを通す (src/api/admin-actor-guard.ts)。 書き出しは
 * 個人データそのものなので、 読み出しも更新と同じ確認にする。 Cc 側が未設定なら誰も使えない (fail-closed)。
 * 本人からの求めを受けた管理者が、本人確認をしたうえで実行する運用とする (Discord 上の誰でも
 * 呼べる入口は作らない)。消すときは `confirm` に対象の user ID を重ねて渡す (取り違えの防止)。
 *
 * 削除の応答には、 削除が届かない保管庫と消えるまでの最長日数 (`not_covered`) と、 削除の後も残したもの (`retained`:
 * 規約違反で止めた依頼者の HMAC と理由の種類、 消える日。 spec/feature/org-key-budget.md D12) を載せる。 HMAC の鍵が
 * 読み込まれておらず組織キー予算の表を引けなかったときは `incomplete` に保管庫を挙げる。
 * 書き出しには管理者の書いたメモ (名簿の note・依頼者メモ) も入るので、 本人へ渡す前に管理者が
 * 中身を確かめる (spec/data/log-retention.md §4.2)。
 *
 * 応答は書き出し本体か件数だけで、ログへは件数と platform だけを出す (ID・本文は出さない)。
 */

import { Hono, type MiddlewareHandler } from "hono";
import { z } from "zod";

import { isPersonId, type PersonalDataRepo } from "../db/personal-data-repo.js";
import type { NotCoveredStore } from "../retention/not-covered.js";
import { isCernereUserId, type SideStorePersonalData } from "../retention/side-store-personal-data.js";
import { eventBus } from "../events.js";
import { createChildLogger } from "../shared/logger.js";

const log = createChildLogger("privacy-api");

const PlatformSchema = z.enum(["discord", "slack", "github", "cernere"]);
type Platform = z.infer<typeof PlatformSchema>;
const EraseSchema = z.object({ confirm: z.string().min(1).max(64) });

export interface PrivacyApiDeps {
  repo: Pick<PersonalDataRepo, "exportPerson" | "erasePersonWithReport">;
  /** 管理トークンの確認 (adminActorGuard)。 GET・DELETE の両方の前に置く。 必須 (渡し忘れで素通しにしない)。 */
  authorize: MiddlewareHandler;
  /** 削除が届かない保管庫と、 消えるまでの最長日数。 */
  notCovered: () => readonly NotCoveredStore[];
  /** 規約違反で止めた依頼者の印を、 止めた日から残す日数 (retention の policyViolationBlockDays)。 */
  policyViolationBlockDays: () => number;
  /** 本体の DB とは別の保管庫。 無ければ本体の DB だけ (cernere は空の結果)。 */
  sideStores?: SideStorePersonalData;
}

function validPersonId(platform: Platform, userId: string): boolean {
  return platform === "cernere" ? isCernereUserId(userId) : isPersonId(platform, userId);
}

const DAY_MS = 24 * 60 * 60 * 1000;

/** 削除の後も残したもの。 */
export interface RetainedItem {
  store: string;
  kept: string;
  reason_kind: string;
  /** 消える日 (ISO)。 解放を待つなど日が決まっていないものは null。 */
  expires_at: string | null;
}

export function privacyRouter(deps: PrivacyApiDeps): Hono {
  const app = new Hono();
  app.use("*", deps.authorize);

  app.get("/people/:platform/:userId", async (c) => {
    const platform = PlatformSchema.safeParse(c.req.param("platform"));
    if (!platform.success) return c.json({ error: "invalid_platform" }, 400);
    const userId = c.req.param("userId");
    if (!validPersonId(platform.data, userId)) return c.json({ error: "invalid_user_id" }, 400);
    const main = platform.data === "cernere"
      ? { platform: platform.data, platform_user_id: userId, exported_at: new Date().toISOString(), stores: {}, incomplete: [] as string[] }
      : await deps.repo.exportPerson(platform.data, userId);
    const side = deps.sideStores && (platform.data === "discord" || platform.data === "cernere")
      ? await deps.sideStores.exportPerson(platform.data, userId)
      : { stores: {}, incomplete: [] as string[] };
    const exported = { ...main, stores: { ...main.stores, ...side.stores }, incomplete: [...main.incomplete, ...side.incomplete] };
    log.info({ platform: platform.data, incomplete: exported.incomplete.length }, "personal data exported");
    return c.json(exported);
  });

  app.delete("/people/:platform/:userId", async (c) => {
    const platform = PlatformSchema.safeParse(c.req.param("platform"));
    if (!platform.success) return c.json({ error: "invalid_platform" }, 400);
    const userId = c.req.param("userId");
    if (!validPersonId(platform.data, userId)) return c.json({ error: "invalid_user_id" }, 400);
    const body = EraseSchema.safeParse(await c.req.json().catch(() => null));
    if (!body.success || body.data.confirm !== userId) {
      return c.json({ error: "confirm_mismatch", detail: "body.confirm must repeat the user id" }, 400);
    }
    const main = platform.data === "cernere"
      ? { counts: {} as Record<string, number>, retained: [], incomplete: [] as string[] }
      : await deps.repo.erasePersonWithReport(platform.data, userId);
    // 本体の DB を消した後に別の保管庫を消す。 開けなかった保管庫は incomplete に挙げる (本体の削除は戻さない)。
    const side = deps.sideStores && (platform.data === "discord" || platform.data === "cernere")
      ? await deps.sideStores.erasePerson(platform.data, userId)
      : { counts: {}, retained: [], incomplete: [] as string[] };
    const counts: Record<string, number> = { ...main.counts, ...side.counts };
    const retained = main.retained;
    const incomplete = [...main.incomplete, ...side.incomplete];
    log.info({ platform: platform.data, retained: retained.length, incomplete: incomplete.length, ...counts }, "personal data erased");
    // 名簿の行が消えたら役職の判定が変わる。/v1/staff の削除と同じ通知を出す。
    if ((counts.staff_members ?? 0) > 0 && (platform.data === "discord" || platform.data === "slack")) {
      eventBus.emit({ type: "staff.access_changed", platform: platform.data, ts: Math.floor(Date.now() / 1000) });
    }
    const days = deps.policyViolationBlockDays();
    const retainedItems: RetainedItem[] = retained.map((mark) => ({
      store: "consult_requester_blocks",
      kept: "止めた依頼者の HMAC と理由の種類 (理由の文は消した)",
      reason_kind: mark.reason_kind,
      expires_at: new Date(mark.created_at + days * DAY_MS).toISOString(),
    }));
    retainedItems.push(...side.retained);
    return c.json({ ok: true, counts, retained: retainedItems, incomplete, not_covered: deps.notCovered() });
  });

  return app;
}
