// Domain: chat-platforms
// 審査の掲示のマージのボタン (P7j)。説明は test_forum_merge.hpp。
#include "notify/test_forum_merge.hpp"

#include "notify/test_forum_controls.hpp"
#include "pr/revisor_work.hpp"
#include "pr/revisor_write.hpp"

namespace concordia::notify {

namespace {

enum class OutcomeKind { merged, failed, unknown, continues };
struct MergeOutcome {
	OutcomeKind kind = OutcomeKind::failed;
	std::string how;	//merged のとき: merged | already_merged | confirmed
	std::string detail;
};

std::optional<std::string> state_rejection(const std::optional<TestSurfaceRow>& surface) {
	if (!surface) return "このテスト候補は既に閉じられたため操作できません。";
	if (surface->check_status != std::optional<std::string>("test_ok")) return "この候補は Test OK ではないためマージできません。";
	if (is_merge_allowed_state(surface->run_state)) return std::nullopt;
	if (surface->run_state == "merged") return "この候補は既にマージ済みです。";
	if (surface->run_state == "merging") return std::string(kMergeInProgressReply);
	return "テストセッションの起動中はマージできません。起動が確定してからやり直してください。";
}

std::optional<MergeTargetPr> find_target(const TestSurfaceRow& surface, const std::vector<MergeTargetPr>& prs) {
	for (const auto& pr : prs) {
		const bool hit = surface.local_pr_id ? pr.id == *surface.local_pr_id
											 : pr.repository == surface.repo_origin && pr.number == static_cast<double>(surface.pr_number);
		if (hit) return pr;
	}
	return std::nullopt;
}

//TS 版 findLocalPrById (読めなければ null)
std::optional<MergeTargetPr> find_by_id(const TestForumMergeRevisor& revisor, const std::string& id) {
	try {
		if (revisor.get) {
			auto target = revisor.get(id);
			return target && target->id == id ? target : std::nullopt;
		}
		for (auto& pr : revisor.list()) {
			if (pr.id == id) return pr;
		}
	} catch (const std::exception&) {
	}
	return std::nullopt;
}

void warn_of(const TestForumMergeDeps& deps, const std::string& message) {
	if (deps.warn) deps.warn(message);
}

//Revisor の応答と実の状態からマージの結果を決める。Discord には触れない
MergeOutcome run_merge(const TestSurfaceRow& surface, const TestForumMergeDeps& deps) {
	std::vector<MergeTargetPr> prs;
	try {
		prs = deps.revisor.list();
	} catch (const std::exception&) {
		return {OutcomeKind::failed, "", "Revisor に local PR の状態を問い合わせられませんでした。マージは要求していません。"};
	}
	const auto target = find_target(surface, prs);
	if (!target) return {OutcomeKind::failed, "", "Revisor の local PR を repo と PR 番号から解決できませんでした。マージは要求していません。"};
	if (!surface.local_pr_id) deps.surfaces->set_local_pr_id(surface.id, target->id);
	if (target->status == "merged") return {OutcomeKind::merged, "already_merged", ""};
	if (target->status != "open") return {OutcomeKind::failed, "", "Revisor でこの local PR は open ではないため、マージは要求していません。"};
	try {
		deps.revisor.merge(target->id);
		return {OutcomeKind::merged, "merged", ""};
	} catch (const pr::RevisorWorkContinues&) {
		return {OutcomeKind::continues, "", ""};
	} catch (const std::exception& error) {
		const auto failure = pr::classify_merge_failure(&error);
		const auto* merge_error = dynamic_cast<const pr::RevisorMergeError*>(&error);
		const auto status = merge_error && merge_error->status() ? std::to_string(*merge_error->status()) : std::string("none");
		const std::string reason = pr::merge_failure_reason_name(failure.reason);
		warn_of(deps, "test-forum merge request failed surface=" + std::to_string(surface.id) + " reason=" + reason + " status=" + status);
		if (failure.reason == pr::MergeFailureReason::already_merged) return {OutcomeKind::merged, "already_merged", ""};
		//Revisor がマージせずに断ったと分かるときだけは、マージが走っていないと言える
		if (failure.refused) return {OutcomeKind::failed, "", failure.detail};
		//応答を失った・届かない・分からない失敗は、Revisor が続けている恐れを否定できない。マージ済みを読めたときだけ確定する
		const auto current = find_by_id(deps.revisor, target->id);
		if (current && current->status == "merged") return {OutcomeKind::merged, "confirmed", ""};
		return {OutcomeKind::unknown, "", merge_unknown_detail(reason)};
	}
}

} // namespace

void merge_test(const MergeInteraction& interaction, const std::optional<TestSurfaceRow>& surface, const TestForumMergeDeps& deps) {
	if (const auto rejection = state_rejection(surface)) {
		interaction.reply(*rejection);
		return;
	}
	if (!deps.is_merge_user_allowed || !deps.is_merge_user_allowed(interaction.user_id)) {
		interaction.reply("マージは社員名簿の管理職以上だけが実行できます。");
		return;
	}
	auto& surfaces = *deps.surfaces;
	const auto id = surface->id;
	//受付は DB の条件付き更新で 1 件に絞る
	if (!surfaces.claim_merge(id)) {
		const auto current = surfaces.find_open(id);
		interaction.reply(state_rejection(current).value_or("この候補は現在マージを受け付けられません。"));
		return;
	}
	auto claimed = [&] {
		if (auto current = surfaces.find_open(id)) return *current;
		auto fallback = *surface;
		fallback.run_state = "merging";
		return fallback;
	}();
	const bool pressed_controls = claimed.controls_message_id && interaction.message_id == *claimed.controls_message_id;
	try {
		//受付の応答そのものでボタンを外す (知らせの投稿は記録なので、ボタンだけを外す)
		interaction.update(pressed_controls ? MergeView::controls : MergeView::clear, claimed);
	} catch (const std::exception& error) {
		//Revisor にはまだ何も頼んでいない。受付を示せなかった操作は動かさず、押し直せるよう戻す
		surfaces.release_merge(id);
		warn_of(deps, "test-forum merge acknowledgement failed surface=" + std::to_string(id) + ": " + error.what());
		return;
	}
	const auto best_effort = [&deps, id](const std::string& label, const std::function<void()>& run) {
		try {
			run();
		} catch (const std::exception& error) {
			warn_of(deps, "test-forum merge " + label + " failed surface=" + std::to_string(id) + ": " + error.what());
		}
	};
	const auto& ui = deps.ui;
	//押されていない側 (操作面) のボタンも外し、受付を押した本人へ知らせる
	if (!pressed_controls && claimed.controls_message_id && ui) best_effort("controls hide", [&] { ui->refresh_controls(claimed); });
	best_effort("acceptance reply", [&] { interaction.follow_up(std::string(kMergeAcceptedReply)); });
	const auto outcome = run_merge(claimed, deps);
	if (!ui) warn_of(deps, "test-forum merge thread notices unavailable surface=" + std::to_string(id) + ": guild is missing");
	const auto pr_number = static_cast<double>(surface->pr_number);
	const auto& user = interaction.user_id;

	if (outcome.kind == OutcomeKind::merged) {
		//マージの記録を先に確定する。この後の Discord の更新の失敗はマージの結果を変えない
		surfaces.mark_merged(id);
		if (deps.info) deps.info("test-forum merge completed surface=" + std::to_string(id) + " outcome=" + outcome.how);
		const auto merged = surfaces.find_open(id);
		if (ui) {
			best_effort("completion notice", [&] { ui->post_notice(merged.value_or(claimed), merge_succeeded_notice(pr_number, user, outcome.how)); });
			if (merged && merged->controls_message_id) best_effort("controls refresh", [&] { ui->refresh_controls(*merged); });
		}
		return;
	}
	if (outcome.kind == OutcomeKind::continues) {
		//受付は残す。終わりは settle_late_merge が書く
		if (deps.info) deps.info("test-forum merge continues in revisor surface=" + std::to_string(id));
		if (ui) best_effort("continues notice", [&] { ui->post_notice(claimed, merge_continues_notice(pr_number, user)); });
		return;
	}
	if (outcome.kind == OutcomeKind::unknown) {
		//受付は残す。Revisor で merged / closed に決まれば同期がスレッドを閉じる
		warn_of(deps, "test-forum merge outcome unknown surface=" + std::to_string(id) + "; keeping the merge claim");
		if (ui) best_effort("unknown notice", [&] { ui->post_notice(claimed, merge_unknown_notice(pr_number, user, outcome.detail)); });
		return;
	}
	surfaces.release_merge(id);
	const auto released = surfaces.find_open(id).value_or(claimed);
	if (ui) best_effort("failure notice", [&] { ui->post_notice(released, merge_failed_notice(pr_number, user, outcome.detail)); });
	if (released.check_status != std::optional<std::string>("test_ok") || !is_merge_allowed_state(released.run_state)) return;
	best_effort("pressed controls restore", [&] { interaction.edit_reply(pressed_controls ? MergeView::controls : MergeView::merge_button, released); });
	if (!pressed_controls && released.controls_message_id && ui) best_effort("controls restore", [&] { ui->refresh_controls(released); });
}

bool settle_late_merge(const pr::RevisorSettled& settled, const TestForumMergeDeps& deps) {
	using End = pr::RevisorSettled::End;
	auto& surfaces = *deps.surfaces;
	for (const auto& row : surfaces.list_open()) {
		if (row.run_state != "merging" || row.local_pr_id != std::optional<std::string>(settled.local_pr_id)) continue;
		if (settled.end == End::done) surfaces.mark_merged(row.id);
		if (settled.end == End::failed) surfaces.release_merge(row.id);
		if (!deps.ui) return false;
		const auto now = surfaces.find_open(row.id).value_or(row);
		try {
			deps.ui->post_notice(now, pr::describe_settled(settled));
			if (settled.end != End::unknown && now.controls_message_id) deps.ui->refresh_controls(now);
			return true;
		} catch (const std::exception& error) {
			warn_of(deps, "test-forum late merge notice failed surface=" + std::to_string(row.id) + ": " + error.what());
			return false;
		}
	}
	return false;
}

} // namespace concordia::notify
