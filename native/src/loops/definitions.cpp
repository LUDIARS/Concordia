// Domain: workflow-loops
// @spec ワークフローのループの見える化 / 2. 段の表
#include "loops/definitions.hpp"

#include <algorithm>

namespace concordia::loops {

namespace {

Workflow named(std::string_view id, std::string_view title) {
	Workflow out;
	out.id = id;
	out.title = title;
	return out;
}

Workflow gen5() {
	auto out = named(id::kGen5, "Gen5");
	out.steps = {
		{"遊ぶ", {"1"}, "感想が届く", "自動で遊ぶ: ig:playtest-review・vo:ai-playtest-review"},
		{"感想", {"2"}, "議論がまとまる", "ig:feedback-stacked・cf:comment ほか"},
		{"議論", {"3"}, "改善の提案が出る", "di:discussion-concluded"},
		{"提案", {"4"}, "提案を振り分けて、Conflux へ渡す", "改善の提案: cc:gen5-proposal・cc:gen5-triage"},
		{"試作", {"5"}, "採用されて、Actio のタスクになる", "試作の流れ管理: cc:gen5-relayed・cf:adoption ほか"},
		{"自走", {"6"}, "実装が始まる", "スプリント自走: cc:gen5-actio-task"},
		{"実装・審査", {"7"}, "マージされる", "実装・審査・取り込み: cc:gen5-review-started ほか"},
		{"再試遊", {"8"}, "もう一度、自動で遊ぶ", "merge-return:queued・cc:gen5-replay-started"},
	};
	out.lap_unit = "周め";
	out.lap_about = "7 か 8 から 1 に戻った回数";
	out.back = "届いた知らせの段へ動きます。7 か 8 から 1 に戻ったときだけ、周が 1 つ増えます。";
	out.source = "Cc の変更の記録と、マージの受付の記録";
	out.warning = "C++ 版では「提案」の振り分けと「再試遊」を動かす手がまだありません。ほかのサービスから知らせが来なければ、輪はそこで止まります。";
	return out;
}

Workflow auto_loop() {
	auto out = named(id::kAutoLoop, "オートループ");
	out.steps = {
		{"待ち", {"waiting"}, "Nexus が選び、点検する", ""},
		{"人の返事", {"humanReply"}, "人の権限が要る作業だけ。判断カードで承認する", ""},
		{"届け出", {"claim"}, "Cc が「取ってよい」と返す", ""},
		{"作業", {"held", "unknown"}, "Nexus から結果が届く", ""},
		{"結果", {"completed", "already_done", "failed", "timed_out", "returned", "released"}, "次の作業を選ぶ", ""},
	};
	out.lap_unit = "件め";
	out.lap_about = "今日 (4:00 から) の作業";
	out.back = "失敗、時間切れ、始めずに返した作業は、待ちに戻ります。";
	out.source = "Nexus から届く状況と、作業の届け出";
	out.link = "/control";
	out.link_label = "判断カードを開く";
	return out;
}

Workflow review() {
	auto out = named(id::kReview, "PR の審査");
	out.steps = {
		{"順番待ち", {"queued"}, "Revisor が審査を始める", ""},
		{"審査中", {"running", "failed", "action_required"}, "全部の検査に通る。落ちたら、直して同じ PR で再審査する", ""},
		{"合格", {"test_ok"}, "マージされる", ""},
		{"マージ", {"merged", "closed"}, "次の PR が出る", ""},
	};
	out.lap_unit = "回め";
	out.lap_about = "審査";
	out.back = "落ちた、または要対応なら、直して同じ PR で審査をやり直します。";
	out.source = "Revisor の PR の一覧";
	out.link = "/prs";
	out.link_label = "PR の画面を開く";
	out.detour = Detour{1, 0, "直して再審査"};
	out.lap_ends = {"failed", "action_required", "test_ok"};
	out.lap_begins = {"queued", "running"};
	return out;
}

Workflow sprint() {
	auto out = named(id::kSprint, "スプリント");
	out.steps = {
		{"計画", {"planning"}, "人が承認・確定する", ""},
		{"実装", {"implementation"}, "作業がそろい、確認へ出す", ""},
		{"受入確認", {"acceptance"}, "人が承認・確定する", ""},
		{"振り返り", {"retrospective"}, "人が承認・確定する", ""},
		{"次の計画", {"next_planning", "closed"}, "次のスプリントが始まる", "next_planning"},
	};
	out.lap_unit = "本め";
	out.lap_about = "このチームのスプリント";
	out.back = "「差し戻す」で前の段へ戻ります。「保留する」の間は動きません。";
	out.source = "Actio から届くスプリントの今の様子";
	out.link = "/control";
	out.link_label = "スプリントの画面を開く";
	out.detour = Detour{2, 1, "差し戻し"};
	return out;
}

Workflow daily_goal() {
	auto out = named(id::kDailyGoal, "デイリーゴール");
	out.steps = {
		{"投稿", {"draft"}, "ゴールがそろい、登録される", "daily_goal_drafts: open"},
		{"見守り", {"running"}, "達成、人の停止、締切のどれか", "running (on_track・behind・stalled)"},
		{"まとめ", {"stopping"}, "その日のまとめができる", "close_state: stopping"},
		{"記録", {"summarized", "journaled", "posted"}, "Memoria へ書けたら翌日へ", "close_state: summarized・journaled・posted"},
	};
	out.lap_unit = "回め";
	out.lap_about = "今日の確認";
	out.back = "不調なら知らせを出し、見守りを続けます。";
	out.source = "ゴール、確認、1 日のまとめの記録";
	return out;
}

Workflow cron_job() {
	auto out = named(id::kCronJob, "定時ジョブ");
	out.steps = {
		{"時刻", {"scheduled"}, "時刻になる", "予定の時刻"},
		{"材料", {"collecting"}, "渡す材料を読み取れる", "材料を集める"},
		{"送る", {"pending"}, "宛先が受け取る", ""},
		{"受領", {"acked"}, "結果が返る", ""},
		{"結果", {"done", "failed"}, "次の時刻を待つ", ""},
	};
	out.lap_unit = "通め";
	out.lap_about = "今回の指令";
	out.back = "期限までに返らなければ、同じ宛先へ送り直します。最初を入れて 3 回までです。";
	out.source = "定時ジョブの指令と、送った控え";
	out.detour = Detour{3, 2, "送り直し"};
	return out;
}

Workflow triage() {
	auto out = named(id::kTriage, "朝の棚卸し");
	out.steps = {
		{"読む", {"reading"}, "Actio を読み終える", "08:00 に始まる"},
		{"分類", {"classified"}, "整理案ができる", "unmet・duplicate・stale ほか"},
		{"判断", {"pending"}, "管理者が答える", ""},
		{"反映", {"approved", "applying"}, "Actio を直し、読み直して確かめる", ""},
		{"終わり", {"finished"}, "翌朝の 8:00", ""},
	};
	out.lap_about = "今日の分";
	out.back = "「保留する」を選んだ整理案は反映しません。";
	out.source = "棚卸しの記録";
	out.link = "/control";
	out.link_label = "判断カードを開く";
	return out;
}

Workflow ana_flow() {
	auto out = named(id::kAna, "運営エンジン");
	out.steps = {
		{"頼む", {"ask"}, "相手が終わりを返す", "フロー定義の ask"},
		{"確かめる", {"probe"}, "結果が分かる", "返事が途絶えた頼みごと"},
		{"人の判断", {"person"}, "決められた役割の人が答える", "person・waiting_person・blocked・paused"},
		{"終わり", {"completed", "failed", "cancelled", "timed_out"}, "次の仕事が始まる", ""},
	};
	out.lap_unit = "周め";
	out.lap_about = "同じ段に入った回数";
	out.back = "フローの定義で決まります。同じ段に入れる回数にも上限があります。";
	out.source = "運営エンジンの台帳";
	out.link = "/ana";
	out.link_label = "この実行を開く";
	out.item_link = "/ana#run=";
	out.ordered = false;
	return out;
}

Workflow path(std::string_view id, std::string_view title, std::vector<Step> steps, std::optional<std::size_t> person = std::nullopt) {
	auto out = named(id, title);
	out.loops = false;
	out.steps = std::move(steps);
	out.person = person;
	return out;
}

std::vector<Workflow> build() {
	return {review(), sprint(), gen5(), auto_loop(), cron_job(), daily_goal(), triage(), ana_flow(),
		//federation_tasks は「段/状態」を 1 つの名前にして数える
		path(id::kTask, "タスク台帳", {{"待ち", {"queued"}, "", ""}, {"精査", {"review"}, "", ""}, {"作業", {"work"}, "", ""}, {"済み", {"done"}, "", ""}}),
		path(id::kIssue, "GitHub Issue",
			{{"受付", {"queued", "ready"}, "", ""}, {"承認待ち", {"awaiting_approval"}, "", ""}, {"作業", {"dispatching", "dispatch_unknown", "running"}, "", ""},
				{"審査", {"pr_submitted", "review_passed"}, "", ""}, {"PR 公開", {"published"}, "", ""}},
			1),
		path(id::kBounty, "バグバウンティ",
			{{"受付", {"received", "needs_info"}, "", ""}, {"採用", {"accepted"}, "", ""}, {"修正", {"fix_pending", "fixing"}, "", ""}, {"PR 提出", {"fix_submitted"}, "", ""},
				{"反映", {"deployed"}, "", ""}}),
		path(id::kDesk, "依頼窓口",
			{{"受付", {"accepted"}, "", ""}, {"起動", {"launching", "launch_unknown"}, "", ""}, {"作業", {"running"}, "", ""}, {"終わり", {"finished"}, "", ""}}),
		path(id::kProposal, "起動の提案", {{"返事待ち", {"pending", "site_pending"}, "", ""}, {"承認", {"approved"}, "", ""}, {"起動", {"launched"}, "", ""}}, 0),
		path(id::kKnowledge, "ナレッジフロー",
			{{"取得", {"fetch"}, "", ""}, {"裏付け", {"evidence"}, "", ""}, {"評価", {"evaluate"}, "", ""}, {"判断", {"review"}, "", ""}, {"済み累計", {"done"}, "", ""}}, 3),
		path(id::kConfirm, "動作確認", {{"起動待ち", {"pending"}, "", ""}, {"確認中", {"confirming"}, "", ""}, {"確認済み", {"confirmed"}, "", ""}}, 1),
		path(id::kDirector, "Director の案件",
			{{"待ち", {"pending"}, "", ""}, {"進行中", {"active"}, "", ""}, {"止まり", {"blocked"}, "", ""}, {"完了", {"completed"}, "", ""}}, 2)};
}

} // namespace

std::optional<std::size_t> Workflow::position(std::string_view code) const {
	for (std::size_t i = 0; i < steps.size(); ++i) {
		if (std::ranges::find(steps[i].codes, code) != steps[i].codes.end()) return i;
	}
	return std::nullopt;
}

std::string_view name_of(Condition value) {
	switch (value) {
	case Condition::human: return "human";
	case Condition::late: return "late";
	case Condition::moving: return "moving";
	case Condition::resting: return "resting";
	case Condition::unknown: break;
	}
	return "unknown";
}

const std::vector<Workflow>& workflows() {
	static const std::vector<Workflow> kAll = build();
	return kAll;
}

const Workflow* find_workflow(std::string_view id) {
	const auto& all = workflows();
	const auto found = std::ranges::find(all, id, &Workflow::id);
	return found == all.end() ? nullptr : &*found;
}

} // namespace concordia::loops
