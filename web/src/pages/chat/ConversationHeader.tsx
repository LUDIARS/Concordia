import type { ReactNode } from "react";
import { Link } from "react-router-dom";

export function ConversationHeader({ title, note, children }: { title: string; note: string; children?: ReactNode }) {
  return (
    <header className="flex shrink-0 flex-wrap items-center gap-2 border-b border-border bg-surface p-3 sm:px-5">
      <Link to="/chat" className="text-sm text-accent md:hidden">← 一覧</Link>
      <div className="min-w-0 flex-1">
        <h1 className="truncate text-base font-semibold">{title}</h1>
        <p className="mt-0.5 truncate text-xs text-subtle">{note}</p>
      </div>
      {children}
    </header>
  );
}
