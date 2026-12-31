import { Route, Routes, useMatch } from "react-router-dom";
import { Nav, type NavItem } from "./components/Nav.js";
import { Monitor } from "./pages/Monitor.js";
import { WorkerTokens } from "./pages/WorkerTokens.js";
import { Work } from "./pages/Work.js";
import { Chores } from "./pages/Chores.js";
import { Desk } from "./pages/Desk.js";
import { Voice } from "./pages/Voice.js";
import { Control } from "./pages/Control.js";
import { Management } from "./pages/Management.js";
import { SessionChat } from "./pages/session-chat/SessionChat.js";
import { Chat } from "./pages/Chat.js";
import { WorkItems } from "./pages/WorkItems.js";
import { Dictionary } from "./pages/Dictionary.js";
import { SessionLogs as SessionLogDetail } from "./pages/session-logs/SessionLogs.js";
import { Sessions } from "./pages/Sessions.js";
import { ReportView } from "./pages/ReportView.js";
import { Reports } from "./pages/Reports.js";
import { SessionLogs } from "./pages/SessionLogs.js";
import { WsCleanup } from "./pages/WsCleanup.js";
import { MuseInstructions } from "./pages/MuseInstructions.js";
import { Library } from "./pages/Library.js";
import { Setup } from "./pages/Setup.js";
import { Skills } from "./pages/Skills.js";
import { Delegation } from "./pages/Delegation.js";
import { Staff } from "./pages/Staff.js";
import { Manuals } from "./pages/Manuals.js";
import { Subsidiaries } from "./pages/Subsidiaries.js";
import { Settings } from "./pages/Settings.js";
import { PrQueue } from "./pages/PrQueue.js";
import { Inbox } from "./pages/Inbox.js";
import { Director } from "./pages/Director.js";
import { CostFeed } from "./pages/CostFeed.js";
import { Federation } from "./pages/Federation.js";
import { Taskflow } from "./pages/Taskflow.js";
import { TaskflowConfirmations } from "./pages/TaskflowConfirmations.js";
import { RuntimeVersion } from "./components/RuntimeVersion.js";
import { Teams } from "./pages/Teams.js";
import { Departments } from "./pages/Departments.js";
import { RequesterProfiles } from "./pages/RequesterProfiles.js";
import { OrgBudget } from "./pages/OrgBudget.js";
import { Bounty } from "./pages/Bounty.js";
import { ProjectCodes } from "./pages/ProjectCodes.js";
import { DeveloperTools } from "./pages/DeveloperTools.js";
import { Rules } from "./pages/Rules.js";
import { SessionRuns } from "./pages/SessionRuns.js";
import { useLoopsPage } from "./lib/use-loops-page.js";
import { TeamFilterProvider, TeamSelect } from "./lib/TeamFilterContext.js";

const NAV: NavItem[] = [
  { to: "/control", label: "オーバービュー", section: "チーム" },
  { to: "/workplace", label: "職場", section: "チーム" },
  { to: "/chat", label: "会話", section: "チーム" },
  { to: "/inbox", label: "未回答", section: "チーム" },
  { to: "/teams", label: "Teams", section: "チーム" },
  { to: "/", label: "Monitor", section: "チーム" },
  { to: "/work", label: "Work", section: "チーム" },
  { to: "/work-items", label: "作業の一覧", section: "チーム" },
  { to: "/desk", label: "依頼窓口", section: "チーム" },
  { to: "/voice", label: "音声バディ", section: "チーム" },
  { to: "/management", label: "CDGD管理", section: "チーム" },
  { to: "/director", label: "Director", section: "チーム" },
  { to: "/taskflow", label: "Taskflow", section: "チーム" },
  { to: "/staff", label: "社員", section: "チーム" },
  { to: "/subsidiaries", label: "子会社", section: "チーム" },
  { to: "/departments", label: "部署", section: "チーム" },
  { to: "/requester-profiles", label: "依頼者メモ", section: "チーム" },
  { to: "/org-budget", label: "組織キー予算", section: "チーム" },
  { to: "/bounty", label: "バグバウンティ", section: "チーム" },
  { to: "/prs", label: "PRs", section: "レビュー・PR" },
  { to: "/taskflow/confirmations", label: "確認チェックシート", section: "レビュー・PR" },
  { to: "/reports", label: "Reports", section: "レビュー・PR" },
  { to: "/delegation", label: "Delegation", section: "レビュー・PR" },
  { to: "/cost", label: "Cost", section: "運用" },
  { to: "/session-logs", label: "作業ログ", section: "運用" },
  { to: "/ws-cleanup", label: "整理", section: "運用" },
  { to: "/library", label: "記憶整理", section: "運用" },
  { to: "/federation", label: "拠点", section: "運用" },
  { to: "/workers", label: "ワーカー", section: "運用" },
  { to: "/session-runs", label: "頼んだ仕事", section: "運用" },
  { to: "/muse-instructions", label: "Muse 指令", section: "運用" },
  { to: "/rules", label: "ルール", section: "運用" },
  { to: "/dictionary", label: "組織の辞書", section: "運用" },
  { to: "/projects", label: "プロジェクト", section: "設定" },
  { to: "/skills", label: "Skills", section: "設定" },
  { to: "/developer-tools", label: "開発ツール", section: "設定" },
  { to: "/manuals", label: "マニュアル", section: "設定" },
  { to: "/setup", label: "Setup", section: "設定" },
  { to: "/settings", label: "設定", section: "設定" },
];

/** C++ 版だけの画面。無いときはメニューに出さない */
const LOOPS: NavItem = { to: "/loops", label: "ループ", section: "チーム", outside: true };

export function App() {
  const hasLoops = useLoopsPage();
  const isChat = useMatch("/sessions/:id") !== null;
  const isWorkplace = useMatch("/workplace/*") !== null;
  const isPeerChat = useMatch("/chat/*") !== null;
  const isConversation = isChat || isWorkplace || isPeerChat;
  return (
    <TeamFilterProvider>
    <div className={`flex flex-col ${isConversation ? "h-dvh overflow-hidden" : "min-h-full"}`}>
      <header className="shrink-0 border-b border-border bg-surface px-3 sm:px-6 py-3 flex flex-wrap items-center gap-x-3 gap-y-2">
        <span className="text-lg font-semibold whitespace-nowrap">
          <span className="text-accent">●</span> Concordia
        </span>
        <RuntimeVersion />
        <span className="text-subtle text-xs hidden md:inline">multi-agent session coordinator</span>
        <span className="ml-auto"><TeamSelect /></span>
      </header>
      <div className="flex min-h-0 flex-1">
        <Nav items={hasLoops ? [...NAV, LOOPS] : NAV} />
      <main className={`min-h-0 min-w-0 flex-1 ${isConversation ? "flex overflow-hidden" : "px-3 sm:px-6 py-4"}`}>
        <Routes>
          <Route path="/" element={<Monitor />} />
          <Route path="/inbox" element={<Inbox />} />
          <Route path="/teams" element={<Teams />} />
          <Route path="/departments" element={<Departments />} />
          <Route path="/requester-profiles" element={<RequesterProfiles />} />
          <Route path="/org-budget" element={<OrgBudget />} />
          <Route path="/bounty" element={<Bounty />} />
          <Route path="/work" element={<Work />} />
          <Route path="/work-items" element={<WorkItems />} />
          <Route path="/dictionary" element={<Dictionary />} />
          <Route path="/chat" element={<Chat />} />
          <Route path="/chat/session/:site/:run" element={<Chat />} />
          <Route path="/chores" element={<Chores />} />
          <Route path="/desk" element={<Desk />} />
          <Route path="/voice" element={<Voice />} />
          <Route path="/control" element={<Control />} />
          <Route path="/management" element={<Management />} />
          <Route path="/director" element={<Director />} />
          <Route path="/taskflow" element={<Taskflow />} />
          <Route path="/taskflow/confirmations" element={<TaskflowConfirmations />} />
          <Route path="/prs" element={<PrQueue />} />
          <Route path="/sessions" element={<Sessions />} />
          <Route path="/workplace" element={<SessionChat />} />
          <Route path="/workplace/:id" element={<SessionChat />} />
          <Route path="/sessions/:id/logs" element={<SessionLogDetail />} />
          <Route path="/sessions/:id" element={<SessionChat />} />
          <Route path="/reports" element={<Reports />} />
          <Route path="/reports/:id" element={<ReportView />} />
          <Route path="/session-logs" element={<SessionLogs />} />
          <Route path="/skills" element={<Skills />} />
          <Route path="/developer-tools" element={<DeveloperTools />} />
          <Route path="/cost" element={<CostFeed />} />
          <Route path="/ws-cleanup" element={<WsCleanup />} />
          <Route path="/library" element={<Library />} />
          <Route path="/delegation" element={<Delegation />} />
          <Route path="/manuals" element={<Manuals />} />
          <Route path="/staff" element={<Staff />} />
          <Route path="/subsidiaries" element={<Subsidiaries />} />
          <Route path="/federation" element={<Federation />} />
          <Route path="/workers" element={<WorkerTokens />} />
          <Route path="/session-runs" element={<SessionRuns />} />
          <Route path="/muse-instructions" element={<MuseInstructions />} />
          <Route path="/rules" element={<Rules />} />
          <Route path="/projects" element={<ProjectCodes />} />
          <Route path="/setup" element={<Setup />} />
          <Route path="/settings" element={<Settings />} />
        </Routes>
      </main>
      </div>

      <footer className="shrink-0 border-t border-border bg-surface px-3 sm:px-6 py-2 text-xs text-subtle">
        <a href="https://github.com/LUDIARS/Concordia" target="_blank" rel="noreferrer">
          LUDIARS/Concordia
        </a>
        {" · "}loopback 11111
      </footer>
    </div>
    </TeamFilterProvider>
  );
}
