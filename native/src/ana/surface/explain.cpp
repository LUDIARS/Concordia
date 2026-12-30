// Domain: ana-engine
// @spec ANA-Cc (運営エンジン) の実装の決めごと / 5. 組み込みと設定 / 5.4 カード・画面・計測
#include "ana/surface/explain.hpp"

#include "shared/iso_time.hpp"

#include <algorithm>
#include <map>

namespace concordia::ana::surface {

namespace {

constexpr std::int64_t kJapanMs = 9LL * 3600 * 1000;

std::string in_brackets(std::string_view text) { return "「" + std::string(text) + "」"; }

//結論の行き先を 1 文にする
std::string leads_to(const FlowDefinition& flow, const FlowState& state, const char* outcome) {
	const auto found = state.result.find(outcome);
	const FlowState* next = found == state.result.end() ? nullptr : flow.state(found->second);
	if (next == nullptr) return "行き先が決まっていません。";
	if (!next->end) return "次の工程" + in_brackets(next->summary) + "へ進みます。";
	//完了だけは、条件と証跡が揃わなければその終わりにならない
	const std::string when = *next->end == RunStatus::completed ? "完了の条件が揃っていれば、" : "";
	return when + in_brackets(next->summary) + "として、この実行は" + std::string(status_text(*next->end)) + "で終わります。";
}

const std::map<std::string_view, Reason>& reasons() {
	static const std::map<std::string_view, Reason> known{
		{"decision", {"人の答えを待っています", "判断に答えてください"}},
		{"reauth", {"始めた本人の認証が切れています", "始めた本人が認証し直すと続きます。Cc に本人の資格を渡す口はまだ無いので、続けられなければ取り消してください"}},
		{"publication", {"正規の公開がまだ確かめられていません", "公開が済んだら確かめ直してください"}},
		{"incomplete", {"完了の条件が揃っていません", "足りない証跡を画面で確かめ、揃ったら確かめ直してください"}},
		{"loop-limit", {"同じ工程のやり直しが上限に達しました", "原因を直してから、取り消して始め直してください"}},
		{"pin-lost", {"始めたときに固定したサービスの宣言を引けません", "取り消して、今の宣言で始め直してください"}},
		{"bad-input", {"次の工程に渡す値が宣言と合いません", "取り消して、入力を直して始め直してください"}},
		{"not-allowed", {"このサービスへの依頼が今は許されていません", "許可の設定を直すか、取り消してください"}},
		{"conflict", {"サービスの記録が食い違っています", "サービスの側の記録を直してから、確かめ直してください"}},
		{"bad-result", {"返ってきた結果が宣言と合いません", "サービスの側を確かめてから、確かめ直してください"}},
		{"mismatch", {"頼んだ対象と違う物の答えが返りました", "サービスの側で対象の版を確かめてから、確かめ直してください"}},
		{"refused", {"サービスが依頼を断りました", "権限か版を直してから、確かめ直してください"}},
		{"unconfirmed", {"結果を確かめられません (失敗とは限りません)", "サービスの側の記録を見てから、確かめ直してください"}},
		{"not-accepted", {"依頼を受け付けてもらえません", "サービスの稼働を見てから、確かめ直してください"}},
		{"effect-unresolved", {"どこまで反映されたかが分かりません", "サービスの側で反映の範囲を確かめてください"}},
	};
	return known;
}

} // namespace

Consequences consequences(const FlowDefinition& flow, const FlowState& state, const Action* action) {
	Consequences out;
	out.deny = "拒否すると、" + leads_to(flow, state, "denied");
	out.expire = "期限を過ぎると、" + leads_to(flow, state, "expired");
	if (!state.ask) {
		out.allow = "許可すると、" + leads_to(flow, state, "approved");
	} else if (action == nullptr) {
		out.allow = "許可すると、外のサービスに依頼が出ます。固定した宣言を引けないので、内容は確かめられません。";
		out.writes = true;
	} else {
		out.writes = action->exec.write;
		out.allow = "許可すると、" + in_brackets(action->summary) + "を 1 回だけ頼みます。" +
			(out.writes ? "これは書込で、許可の後で元に戻せるとは限りません。" : "読むだけで、何も書き換えません。");
	}
	return out;
}

Reason reason_of(const Run& run) {
	if (const auto found = reasons().find(run.reason); found != reasons().end()) return found->second;
	if (run.status == RunStatus::cancelling) return {"取消を確かめています", "止まったことが分かるまでお待ちください"};
	if (run.status == RunStatus::waiting_person || run.status == RunStatus::blocked) return {"待っている結果がまだ出ていません", "結果が出たら確かめ直してください"};
	return {};
}

bool stalled(const Run& run, const FlowState& state, std::int64_t now) {
	if (run.status != RunStatus::running && run.status != RunStatus::cancelling) return false;
	return now - run.step.entered_at > state.stalled_after_ms;
}

bool needs_attention(const Run& run, bool is_stalled) {
	return is_stalled || run.status == RunStatus::blocked || (run.status == RunStatus::waiting_person && run.reason != "decision");
}

std::string place_text(const Run& run, const FlowState& state) {
	return state.end && !is_terminal(run.status) ? "完了の条件が揃ったかの確認" : state.summary;
}

std::string target_text(const Work& work, const Decision& decision) {
	std::string out = work.basis ? "タスク" + in_brackets(work.basis->goal) + "の版 " + decision.task_revision.substr(0, 8) : in_brackets(work.title);
	if (work.publication) out += "、公開先 " + work.publication->repo + " の " + work.publication->remote_ref.substr(std::string_view("refs/heads/").size());
	if (decision.pin) out += "、機能の版 " + decision.pin->version.text();
	if (decision.rev > 1) out += "、聞き直し " + std::to_string(decision.rev - 1) + " 回目";
	return out;
}

std::string_view status_text(RunStatus value) {
	switch (value) {
	case RunStatus::running: return "進行中";
	case RunStatus::waiting_person: return "人の対応待ち";
	case RunStatus::blocked: return "停止中";
	case RunStatus::paused: return "一時停止";
	case RunStatus::cancelling: return "取消の確認中";
	case RunStatus::completed: return "完了";
	case RunStatus::failed: return "失敗";
	case RunStatus::cancelled: return "取消";
	case RunStatus::timed_out: return "期限切れ";
	}
	return "不明";
}

std::string history_text(const HistoryEntry& entry) {
	static const std::map<std::string_view, std::string_view> known{
		{"workflow.saved", "ワークフローの版を保存した"}, {"workflow.activated", "動かす版を決めた"}, {"workflow.stopped", "新しい実行を止めた"}, {"workflow.skipped", "周期の回を始めなかった"},
		{"run.started", "始めた"}, {"step.entered", "工程に入った"}, {"step.inherited", "前の実行で済んだ登録をそのまま使った"}, {"step.retried", "失敗したのでもう一度試す"},
		{"kick.prepared", "依頼を用意した"}, {"kick.sent", "依頼を送った"}, {"kick.withdrawn", "送る前に取り下げた"}, {"kick.refused", "サービスが依頼を断った"},
		{"kick.unknown", "結果を確かめられない"}, {"kick.not-accepted", "受け付けられていないと確かめた"}, {"fallback", "別の読み方で確かめる"},
		{"result.succeeded", "結果が確定した: 成功"}, {"result.failed", "結果が確定した: 失敗"}, {"result.cancelled", "結果が確定した: 取消"},
		{"result.timed_out", "結果が確定した: 期限切れ"}, {"result.rejected", "宣言と合わない結果を使わなかった"},
		{"decision.opened", "人に判断を求めた"}, {"decision.allowed", "許可された"}, {"decision.denied", "拒否された"}, {"decision.held", "保留のまま残した"},
		{"decision.expired", "判断の期限が切れた"}, {"decision.superseded", "内容が変わったので聞き直した"}, {"answer.rejected", "受けられない回答があった"},
		{"cancel.requested", "取消を頼まれた"}, {"cancel.sent", "サービスに取消を頼んだ"}, {"cancel.given-up", "途中で止めるのをあきらめ、終わりを待つ"},
		{"run.held", "止まった"}, {"run.paused", "一時停止した"}, {"run.resumed", "再開した"}, {"run.rechecked", "確かめ直しを頼まれた"},
		{"run.reauthenticated", "本人が認証し直した"}, {"run.completed", "完了した"}, {"run.failed", "失敗で終わった"}, {"run.cancelled", "取り消して終わった"},
		{"run.timed_out", "期限切れで終わった"}, {"work.rebased", "タスクの版が変わった"}, {"evidence.added", "公開の証跡が届いた"},
		{"conflict", "サービスの記録が食い違った"}, {"conflict.cleared", "食い違いが解けた"}, {"conflict.remains", "食い違いが残っている"},
		{"result.mismatch", "頼んだ対象と違う物の答えだった"}, {"preconditions.confirmed", "始める人が前提を確かめた"}, {"action.rejected", "権限の無い操作を断った"}, {"event.received", "サービスから知らせが届いた"},
		{"event.rejected", "出所の合わない知らせを断った"}, {"event.conflict", "前と食い違う知らせを断った"},
	};
	const auto found = known.find(entry.kind);
	return std::string(found == known.end() ? std::string_view(entry.kind) : found->second);
}

std::string clock_text(std::int64_t epoch_ms) {
	const auto iso = shared::format_iso_ms(epoch_ms + kJapanMs);	//YYYY-MM-DDTHH:MM:SS.sssZ
	return iso.substr(5, 2) + "/" + iso.substr(8, 2) + " " + iso.substr(11, 5);
}

} // namespace concordia::ana::surface
