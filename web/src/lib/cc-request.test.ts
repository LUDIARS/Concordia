import { describe, expect, it } from "vitest";
import { CcError, isDeliveryUncertain } from "./cc-request.js";

const failure = (status: number, code: string | null) => new CcError(status, code, null, "x");

describe("isDeliveryUncertain", () => {
  it("答える期限が過ぎただけの 503 は、断られたのでなく結果不明", () => {
    expect(isDeliveryUncertain(failure(503, "handler_timeout"))).toBe(true);
    expect(isDeliveryUncertain(failure(500, "internal_error"))).toBe(true);
    expect(isDeliveryUncertain(new TypeError("fetch failed"))).toBe(true);
  });
  it("届く前に断られた物は、結果不明にしない", () => {
    expect(isDeliveryUncertain(failure(503, "auto_loop_disabled"))).toBe(false);
    expect(isDeliveryUncertain(failure(409, "card_not_open"))).toBe(false);
    expect(isDeliveryUncertain(failure(401, "admin_token_required"))).toBe(false);
  });
});
