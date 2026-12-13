import { describe, expect, it, vi } from "vitest";
import { PERSONAL_CONTRACT_REFUSED, PERSONAL_PRODUCT_LAUNCHES } from "../../personal-contract/launch-origin.js";
import { gen5SeparateAccountReady } from "../adapters/calliope-one-shot.js";
import { GEN5_CALLIOPE_PERSONAL_PRODUCT, GEN5_DRIVER_LAUNCH_ORIGIN, Gen5CalliopeRunner } from "./calliope-runner.js";

function runner(ready: boolean, text = '{"title":"t","concept":"c"}', personalProduct: "gen5-calliope" | null = "gen5-calliope") {
  const write = vi.fn(async () => ({ ok: true as const, text }));
  const writePersonal = vi.fn(async () => ({ ok: true as const, text }));
  return {
    write, writePersonal,
    runner: new Gen5CalliopeRunner({ personalProduct, separateAccountReady: () => ready, skillBody: async () => "# skill", write, writePersonal }),
  };
}

describe("Gen5CalliopeRunner (ソロモード: T9a の個人プロダクト)", () => {
  it("起点は self-automation、 個人プロダクトの名前は T9a の一覧に載っている", () => {
    expect(GEN5_DRIVER_LAUNCH_ORIGIN).toBe("self-automation");
    expect(PERSONAL_PRODUCT_LAUNCHES).toContain(GEN5_CALLIOPE_PERSONAL_PRODUCT);
  });

  it("別アカウントのキーが無くても、 個人プロダクトとして個人ログインで生成する", async () => {
    const t = runner(false);
    expect(await t.runner.run("tide-open", [])).toEqual({ ok: true, value: { title: "t", concept: "c" } });
    expect(t.writePersonal).toHaveBeenCalledTimes(1);
    expect(t.write).not.toHaveBeenCalled();
  });

  it("別アカウントのキーがあっても個人ログインを使う (持ち主の決定で個人の用途として扱う)", async () => {
    const t = runner(true);
    await t.runner.run("tide-open", []);
    expect(t.writePersonal).toHaveBeenCalledTimes(1);
    expect(t.write).not.toHaveBeenCalled();
  });

  it("出力は検査し、 形が合わなければ invalid", async () => {
    expect(await runner(false, "no json").runner.run("tide-open", [])).toMatchObject({ ok: false, kind: "invalid" });
  });

  it("個人ログインの起動に失敗したら unavailable", async () => {
    const writePersonal = vi.fn(async () => ({ ok: false as const, error: "claude_exit_1" }));
    const r = new Gen5CalliopeRunner({ personalProduct: "gen5-calliope", separateAccountReady: () => false, skillBody: async () => "# s", write: vi.fn(), writePersonal });
    expect(await r.run("tide-open", [])).toEqual({ ok: false, kind: "unavailable", reason: "claude_exit_1" });
  });

  it("別アカウントで動かせるかは runAvailableText と同じ実行先の選び方 (キーの有無だけ)", () => {
    expect(gen5SeparateAccountReady(() => ({ anthropic: false, openai: false }))).toBe(false);
    expect(gen5SeparateAccountReady(() => ({ anthropic: true, openai: false }))).toBe(true);
    expect(gen5SeparateAccountReady(() => ({ anthropic: false, openai: true }))).toBe(true);
  });
});

describe("Gen5CalliopeRunner (組織モード: 個人プロダクトを名乗らない)", () => {
  it("別アカウントのキーがあれば T3 で生成し、 個人ログインは使わない", async () => {
    const t = runner(true, '{"title":"t","concept":"c"}', null);
    expect(await t.runner.run("tide-open", [])).toEqual({ ok: true, value: { title: "t", concept: "c" } });
    expect(t.write).toHaveBeenCalledTimes(1);
    expect(t.writePersonal).not.toHaveBeenCalled();
  });

  it("キーが無ければ T9a が断り、 個人ログインへ落とさない", async () => {
    const t = runner(false, '{}', null);
    expect(await t.runner.run("tide-open", [])).toMatchObject({ ok: false, kind: "refused", reason: expect.stringContaining(PERSONAL_CONTRACT_REFUSED) });
    expect(t.write).not.toHaveBeenCalled();
    expect(t.writePersonal).not.toHaveBeenCalled();
  });
});
