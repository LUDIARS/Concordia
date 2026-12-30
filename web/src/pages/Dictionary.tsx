/**
 * 組織の辞書 (/dictionary)。各自の Nexus から来た更新の提案を見て決める面と、配っている版の面。
 * @implements spec/feature/cc-web-screens.md — 辞書の更新の提案
 */
import { useState } from "react";
import { ProposalsPanel } from "./dictionary/ProposalsPanel.js";
import { VersionsPanel } from "./dictionary/VersionsPanel.js";

export function Dictionary() {
  const [tab, setTab] = useState<"proposals" | "versions">("proposals");
  return (
    <div className="max-w-5xl space-y-4">
      <h1 className="text-xl font-semibold">組織の辞書</h1>
      <div role="group" aria-label="見る面" className="flex gap-2 text-sm">
        {([["proposals", "更新の提案"], ["versions", "配っている版"]] as const).map(([value, label]) => (
          <button key={value} type="button" aria-pressed={tab === value} onClick={() => setTab(value)}
            className={`rounded border px-3 py-1 ${tab === value ? "border-accent bg-accent/15 text-accent" : "border-border text-subtle hover:bg-muted"}`}>{label}</button>
        ))}
      </div>
      {tab === "proposals" ? <ProposalsPanel /> : <VersionsPanel />}
    </div>
  );
}
