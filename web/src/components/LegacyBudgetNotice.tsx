import { Link, useInRouterContext } from "react-router-dom";

/**
 * 旧の予算の画面 (個人の AI 予算・月次予算) に出す、 組織キー予算へ置き換える予定の知らせ
 * (spec/feature/org-key-budget.md §2・§11。 旧の仕組みを外すのは B10)。
 */
export function LegacyBudgetNotice({ name }: { name: string }) {
  // ルーターの外 (単体の描画) でも出せるよう、 そのときは文字だけにする。
  const inRouter = useInRouterContext();
  const target = inRouter ? <Link to="/org-budget" className="underline">組織キー予算</Link> : "組織キー予算";
  return (
    <div role="note" className="rounded border border-warn/60 bg-warn/10 px-3 py-2 text-xs text-warn" data-testid="legacy-budget-notice">
      {name}は{target}に置き換える予定です。
      置き換えたあと、この設定と記録は外します (書き込みには管理トークンが要ります)。
    </div>
  );
}
