import { randomBytes } from "node:crypto";
import { describe, expect, it } from "vitest";
import { registeredEnvNames } from "../config/settings/definitions/index.js";
import {
  WIDGET_CALLER_TOKEN_ENV,
  takeWidgetCallerTokenFromEnv,
  widgetCallerVerified,
} from "./widget-caller-token.js";

function runtimeSecret(bytes = 24): string {
  return randomBytes(bytes).toString("hex");
}

describe("widget-caller-token (CC-UL-INV-13)", () => {
  it("CONCORDIA_WIDGET_CALLER_TOKEN が設定レジストリに登録されている", () => {
    expect(registeredEnvNames().has(WIDGET_CALLER_TOKEN_ENV)).toBe(true);
  });

  it("起動時に env からトークンを取り出して大文字小文字違いも含め全削除する", () => {
    const valid = runtimeSecret(24);
    const env: NodeJS.ProcessEnv = {
      concordia_widget_caller_token: `  ${valid}  `,
      CONCORDIA_WIDGET_CALLER_TOKEN: valid,
      OTHER_ENV: "keep",
    };
    expect(takeWidgetCallerTokenFromEnv(env)).toBe(valid);
    expect(env.concordia_widget_caller_token).toBeUndefined();
    expect(env.CONCORDIA_WIDGET_CALLER_TOKEN).toBeUndefined();
    expect(env.OTHER_ENV).toBe("keep");
  });

  it("32 文字未満や空文字は未設定扱い (null) とし、env からは削除する", () => {
    const shortVal = runtimeSecret(8); // 16 hex chars < 32
    const env: NodeJS.ProcessEnv = { CONCORDIA_WIDGET_CALLER_TOKEN: shortVal };
    expect(takeWidgetCallerTokenFromEnv(env)).toBeNull();
    expect(env.CONCORDIA_WIDGET_CALLER_TOKEN).toBeUndefined();
  });

  it("定数時間照合は 32 文字以上かつ一致時のみ true (fail-closed)", () => {
    const configured = runtimeSecret(24);
    const other = runtimeSecret(24);
    const shortVal = runtimeSecret(8);
    expect(widgetCallerVerified(configured, configured)).toBe(true);
    expect(widgetCallerVerified(`  ${configured}  `, configured)).toBe(true);
    expect(widgetCallerVerified(other, configured)).toBe(false);
    expect(widgetCallerVerified("", configured)).toBe(false);
    expect(widgetCallerVerified(null, configured)).toBe(false);
    expect(widgetCallerVerified(configured, null)).toBe(false);
    expect(widgetCallerVerified(shortVal, shortVal)).toBe(false);
  });
});
