import { describe, expect, it } from "vitest";
import { SubsidiaryProjectScopeSnapshot } from "./project-scope-snapshot.js";

describe("SubsidiaryProjectScopeSnapshot", () => {
  it("読み直すまでは空 (どこも担当しない) で、 読み直すと一覧を返す", async () => {
    const scope = new SubsidiaryProjectScopeSnapshot(async () => ["Cc", "Actio"]);
    expect(scope.current()).toEqual([]);
    await scope.refresh();
    expect(scope.current()).toEqual(["Cc", "Actio"]);
  });

  it("先に始めた遅い読み直しが後の読み直しの結果を上書きしない", async () => {
    const pending: Array<(projects: readonly string[]) => void> = [];
    const scope = new SubsidiaryProjectScopeSnapshot(() => new Promise((resolve) => { pending.push(resolve); }));
    const slow = scope.refresh();
    const fast = scope.refresh();
    pending[1]!(["new"]);
    await fast;
    pending[0]!(["old"]);
    await slow;
    expect(scope.current()).toEqual(["new"]);
  });

  it("定期の読み直しで設定の変更を拾い、 止めた後は読まない", async () => {
    let projects: readonly string[] = ["Cc"];
    let reads = 0;
    const scope = new SubsidiaryProjectScopeSnapshot(async () => { reads++; return projects; });
    await scope.refresh();
    const stop = scope.startRefresh(() => undefined, 5);
    projects = ["Cc", "Actio"];
    await waitFor(() => scope.current().length === 2);
    await stop();
    const after = reads;
    projects = [];
    await new Promise((resolve) => setTimeout(resolve, 30));
    expect(reads).toBe(after);
    expect(scope.current()).toEqual(["Cc", "Actio"]);
  });
});

async function waitFor(done: () => boolean): Promise<void> {
  for (let i = 0; i < 200 && !done(); i++) await new Promise((resolve) => setTimeout(resolve, 5));
  expect(done()).toBe(true);
}
