// Domain: governance
#include "release/confirm.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/fs.hpp>
#include <lapilli/text.hpp>

#include <filesystem>
#include <set>
#include <thread>

namespace concordia::release {

using lapilli::Json;

std::string develop_service_code(const std::string& code) { return code + "-develop"; }

// ---- リポ名 → サービスコード ----

std::string service_map_key(const std::string& cwd) {
	std::string normal = lapilli::fs::to_posix(lapilli::fs::from_utf8(cwd).lexically_normal());
	while (normal.size() > 1 && normal.back() == '/') normal.pop_back();
	if (normal == "/") return "";
	const auto at = normal.rfind('/');
	//大小を畳むのは ASCII だけ (計画の決定 14)
	return lapilli::text::ascii_lower(at == std::string::npos ? normal : normal.substr(at + 1));
}

ServiceMap::ServiceMap(std::function<std::vector<excubitor::Service>()> list, std::function<std::int64_t()> now_ms,
	std::function<void(const std::string&)> warn)
	: list_(std::move(list)), now_ms_(std::move(now_ms)), warn_(std::move(warn)) {}

std::map<std::string, std::string> ServiceMap::load_locked() {
	if (cache_ && now_ms_() - cached_at_ < kServiceMapTtlMs) return *cache_;
	std::map<std::string, std::string> map;
	try {
		for (const auto& service : list_()) {
			//develop 版の行は main 側の写しなので突き合わせに使わない
			if (lapilli::text::ends_with(service.code, "-develop")) continue;
			if (!service.catalog_cwd || service.catalog_cwd->empty()) continue;
			map.emplace(service_map_key(*service.catalog_cwd), service.code);	//先に見つかった方を採る
		}
		cache_ = map;
		cached_at_ = now_ms_();
	} catch (const std::exception& error) {
		//Excubitor が落ちていても確認待ちは積む (service_code は後から埋め直せる)
		if (warn_) warn_(std::string("release/service-map: Excubitor のサービス一覧を取得できなかった: ") + error.what());
		return cache_ ? *cache_ : map;
	}
	return map;
}

std::optional<std::string> ServiceMap::resolve(const std::string& repo_name) {
	const std::lock_guard lock(mutex_);
	const auto map = load_locked();
	const auto it = map.find(lapilli::text::ascii_lower(repo_name));
	if (it == map.end()) return std::nullopt;
	return it->second;
}

// ---- develop へのマージの受け付け ----

std::string build_task_details(const std::string& repo_name, const std::optional<std::string>& service_code, const DevelopMergeEvent& event) {
	const std::string n = std::to_string(event.pr_number);
	std::vector<std::string> lines = {
		repo_name + " の develop に PR #" + n + " がマージされました。 動作確認をお願いします。",
		"",
		"- PR: " + (event.pr_url ? *event.pr_url : "#" + n),
		"- タイトル: " + event.pr_title,
	};
	if (service_code) {
		const auto& code = *service_code;
		lines.insert(lines.end(), {
			"",
			"## 確認手順 (Discord)",
			"",
			"1. `/confirm start " + code + "` — develop 版に切り替えて起動する",
			"2. 動作を確認する",
			"3. `/confirm ok " + code + "` — main に反映して main 版で起動し直す",
			"   (問題があれば `/confirm ng " + code + "` で main 版に戻す)",
		});
	} else {
		lines.insert(lines.end(), {"", "起動を伴わないリポなので、 内容を確認したら `/confirm ok` で main に反映してください。"});
	}
	return lapilli::text::js_join(lines, "\n");
}

actio::Binding select_confirm_binding(const std::vector<actio::Binding>& candidates, const std::string& repo_name) {
	const auto scope = actio::BindingScope::project(lapilli::text::ascii_lower(repo_name));
	std::vector<const actio::Binding*> matches;
	for (const auto& binding : candidates) {
		if (actio::matches_scope(binding.project, binding.repo_path, scope) && !binding.subsidiary_id) matches.push_back(&binding);
	}
	if (matches.size() != 1) throw std::runtime_error("Actio task project binding missing or ambiguous");
	return *matches.front();
}

ConfirmRunsRepository::Created intake_develop_merge(const IntakeDeps& deps, const DevelopMergeEvent& event) {
	const auto repo_name = repo_name_from_origin(event.repo_origin);
	const auto service_code = deps.resolve_service_code ? deps.resolve_service_code(repo_name) : std::nullopt;
	CreateConfirmRunInput input;
	input.repo_origin = event.repo_origin;
	input.repo_name = repo_name;
	input.service_code = service_code;
	input.pr_number = event.pr_number;
	input.pr_title = event.pr_title;
	input.pr_url = event.pr_url;
	auto created = deps.repo->create_if_absent(input);
	if (!created.created && (!deps.create_task || created.row.actio_task_ref)) return created;
	if (deps.create_task) {
		//PR の同じ身元 (sourceRef) で作るので、応答を失っても同じタスクに落ち着く
		if (!created.row.actio_task_ref) {
			ConfirmTaskInput task;
			task.repo_name = repo_name;
			task.source_ref = "confirm:" + event.repo_origin + ":" + std::to_string(event.pr_number);
			task.title = "[確認] " + repo_name + " #" + std::to_string(event.pr_number);
			task.body = build_task_details(repo_name, service_code, event);
			task.kind = "テスト";
			const auto reference = deps.create_task(task);
			deps.repo->set_actio_task_reference(created.row.id, reference);
		}
	}
	if (auto row = deps.repo->find(created.row.id)) created.row = std::move(*row);
	return created;
}

// ---- 状態機械 ----

Json confirm_action_json(const ConfirmActionResult& result) {
	Json out = Json::object();
	out["ok"] = result.ok;
	out["message"] = result.message;
	Json runs = Json::array();
	for (const auto& run : result.runs) runs.push_back(confirm_run_json(run));
	out["runs"] = std::move(runs);
	return out;
}

ConfirmService::ConfirmService(ConfirmServiceDeps deps) : deps_(std::move(deps)) {
	if (!deps_.sleep) deps_.sleep = [](std::chrono::milliseconds ms) { std::this_thread::sleep_for(ms); };
	if (!deps_.git) deps_.git = git_process_command();
	if (!deps_.npm) deps_.npm = npm_process_command();
}

void ConfirmService::log(const std::string& message) const {
	if (deps_.log) deps_.log("release/confirm: " + message);
}

ConfirmActionResult ConfirmService::start(const std::string& service_code, const std::string& approved_by) {
	auto runs = deps_.repo->list_open_for_service(service_code);
	if (runs.empty()) return {false, "確認待ちの変更がありません (" + service_code + ")", {}};

	const auto repo_name = runs.front().repo_name;
	const auto paths = resolve_clone_paths(repo_name, deps_.workspace_roots());
	if (!paths.develop) {
		return {false, "develop クローンが見つかりません (" + repo_name + ")。 tools/ensure-develop-clones.mjs --apply で用意してください", runs};
	}

	const auto synced = sync_develop_clone(deps_.git, *paths.develop);
	if (!synced.ok) return fail(runs, "develop 同期に失敗: " + synced.error.value_or(""));
	const auto develop_sha = synced.stdout_text;
	for (const auto& run : runs) {
		deps_.repo->set_develop_sha(run.id, develop_sha);
		deps_.repo->set_start_approval(run.id, approved_by);
	}

	const auto built = build_clone(*paths.develop, deps_.npm);
	if (!built.ok) return retryable_failure(runs, "ビルドに失敗: " + built.error.value_or(""));

	return in_work(excubitor::kConfirmStartWork, Json{{"service", service_code}, {"sha", develop_sha}, {"built", built.ran}, {"principal", approved_by}},
		[&](const WorkId& work) { return switch_to_develop(work, service_code, develop_sha, built.ran, runs); });
}

ConfirmActionResult ConfirmService::switch_to_develop(const WorkId& work, const std::string& service_code, const std::string& develop_sha, bool built,
	const std::vector<ConfirmRun>& runs) {
	//排他の切り替え: main 版を止めてから develop 版を起動する
	if (const auto stopped = stop(work, "stop-main", service_code); !stopped.ok) {
		if (stopped.stopped) return stopping(runs);
		//止まったと確かめられないまま、同じポートの develop 版は起動しない。動いているなら、起動は何も変えずに終わる
		const auto restored = start_up(work, "keep-main", service_code);
		if (restored.stopped) return stopping(runs);
		return retryable_failure(runs, "main 版を止められませんでした (" +
			std::string(restored.ok ? "main 版は動いています" : "main 版が動いているか分かりません。Excubitor で確かめてください") + "): " + stopped.error);
	}
	const auto started = start_up(work, "start-develop", develop_service_code(service_code), built);
	if (started.stopped) return stopping(runs);
	if (!started.ok) {
		const auto restored = rollback_to_main(work, service_code);
		if (restored.stopped) return stopping(runs);
		const auto message = "develop 版の起動に失敗しました (" + restored_text(restored.ok) + "): " + started.error;
		//答えが切れただけなら、develop の側が悪いとは言えない。待ちのまま残し、もう一度始められるようにする
		return started.unknown ? retryable_failure(runs, message) : fail(runs, message);
	}

	//仕事の口の成功は、死活の確かめまで済んでいる
	const auto alive = work.empty() ? wait_for_liveness(develop_service_code(service_code)) : std::optional<bool>(true);
	if (alive && !*alive) {
		return fail(runs, "develop 版が起動しませんでした (" + restored_text(rollback_to_main(work, service_code).ok) + ")");
	}

	for (const auto& run : runs) deps_.repo->set_status(run.id, "confirming", ErrorUpdate::set(std::nullopt));
	log("confirm started service=" + service_code + " runs=" + std::to_string(runs.size()) + " develop_sha=" + develop_sha);
	return {true,
		service_code + " を develop 版で起動しました (" + std::to_string(runs.size()) + " 件の変更 / " + lapilli::text::js_slice(develop_sha, 0, 7) + ")" +
			(built ? "" : " ※ビルド不要のリポのためビルドはスキップ") + "\n" + "確認できたら `/confirm ok " + service_code +
			"`、 やめるなら `/confirm ng " + service_code + "`",
		deps_.repo->list_open_for_service(service_code)};
}

ConfirmActionResult ConfirmService::ok(const std::string& service_code, const std::string& approved_by) {
	const auto runs = confirming(service_code);
	if (runs.empty()) return {false, "確認中の変更がありません (" + service_code + ")。 先に /confirm start してください", {}};
	std::set<std::string> first_approvers;
	std::set<std::string> approved_shas;
	for (const auto& run : runs) {
		if (run.start_approved_by && !run.start_approved_by->empty()) first_approvers.insert(*run.start_approved_by);
		if (run.develop_sha && !run.develop_sha->empty()) approved_shas.insert(*run.develop_sha);
	}
	if (deps_.separate_approver && (first_approvers.size() != 1 || first_approvers.count(approved_by) > 0)) {
		return {false, "main 反映には、確認開始者とは別 principal の承認が必要です", runs};
	}
	if (approved_shas.size() != 1) return fail(runs, "確認対象の exact develop SHA を一意に確定できません");
	const auto approved_sha = *approved_shas.begin();

	const auto paths = resolve_clone_paths(runs.front().repo_name, deps_.workspace_roots());
	const auto git_cwd = paths.develop ? paths.develop : paths.main;
	if (!git_cwd) return fail(runs, "クローンが見つかりません (" + runs.front().repo_name + ")");

	const auto promoted = promote_develop_to_main(deps_.git, *git_cwd, approved_sha);
	if (!promoted.ok) return fail(runs, "main 反映に失敗: " + promoted.error.value_or(""));

	//main 版で起動し直す。main クローンの同期に失敗しても起動はし、その旨を人に伝える (黙って古い main を動かさない)
	std::string warn;
	if (paths.main) {
		const auto main_sync = sync_main_clone(deps_.git, *paths.main);
		if (!main_sync.ok) warn = "\n⚠️ main クローンの同期は見送りました: " + main_sync.error.value_or("");
	}
	const Promoted done{approved_by, promoted.stdout_text, warn};
	return in_work(excubitor::kConfirmOkWork,
		Json{{"service", service_code}, {"principal", approved_by}, {"sha", promoted.stdout_text}, {"warn", warn}},
		[&](const WorkId& work) { return switch_to_main(work, service_code, done, runs); });
}

ConfirmActionResult ConfirmService::switch_to_main(const WorkId& work, const std::string& service_code, const Promoted& promoted,
	const std::vector<ConfirmRun>& runs) {
	auto warn = promoted.warn;
	if (const auto stopped = stop(work, "stop-develop", develop_service_code(service_code)); !stopped.ok) {
		if (stopped.stopped) return stopping(runs);
		return keep_confirming(runs, "main 反映は済みましたが develop 版を止められませんでした (main 版は起動していません): " + stopped.error);
	}
	const auto started = start_up(work, "start-main", service_code);
	if (started.stopped) return stopping(runs);
	if (!started.ok) {
		const auto message = "main 反映は済みましたが main 版の起動に失敗しました: " + started.error;
		return started.unknown ? keep_confirming(runs, message) : fail(runs, message);
	}

	//反映も起動も済んでいる。確認の行を全部閉じてから、Actio のタスクを閉じる (1 件の失敗で、残りを確認中のままにしない)
	std::set<std::string> first_approvers;
	for (const auto& run : runs) {
		if (run.start_approved_by && !run.start_approved_by->empty()) first_approvers.insert(*run.start_approved_by);
		deps_.repo->set_promotion_approval(run.id, promoted.approved_by);
		deps_.repo->set_status(run.id, "confirmed", ErrorUpdate::set(std::nullopt));
	}
	std::vector<std::string> open_tasks;
	for (const auto& run : runs) {
		try {
			complete_task(run);
		} catch (const std::exception& error) {
			log("confirm task was not completed run=" + run.id + ": " + error.what());
			open_tasks.push_back("#" + std::to_string(run.pr_number));
		}
	}
	if (!open_tasks.empty()) warn += "\n⚠️ Actio の確認タスクを完了にできませんでした: " + lapilli::text::js_join(open_tasks, "、");
	log("confirm ok -> main service=" + service_code + " runs=" + std::to_string(runs.size()) + " main_sha=" + promoted.main_sha +
		" started_by=" + lapilli::text::js_join({first_approvers.begin(), first_approvers.end()}, ",") + " approved_by=" + promoted.approved_by);
	return {true,
		service_code + ": develop を main に反映し、 main 版で起動しました (" + std::to_string(runs.size()) + " 件の確認を完了)" + warn, {}};
}

ConfirmActionResult ConfirmService::ng(const std::string& service_code, const std::optional<std::string>& reason) {
	const auto runs = confirming(service_code);
	if (runs.empty()) return {false, "確認中の変更がありません (" + service_code + ")", {}};
	return in_work(excubitor::kConfirmNgWork, Json{{"service", service_code}, {"reason", reason ? Json(*reason) : Json(nullptr)}},
		[&](const WorkId& work) { return switch_back(work, service_code, reason, runs); });
}

ConfirmActionResult ConfirmService::switch_back(const WorkId& work, const std::string& service_code, const std::optional<std::string>& reason,
	const std::vector<ConfirmRun>& runs) {
	const auto restored = rollback_to_main(work, service_code);
	if (restored.stopped) return stopping(runs);
	if (!restored.ok) {
		//確認中のままにする。もう一度 ng を出せば、続きから戻せる
		const std::string message = "main 版に戻せませんでした。もう一度 `/confirm ng " + service_code + "` を試すか、Excubitor で起動してください";
		return keep_confirming(runs, service_code + ": " + message);
	}
	for (const auto& run : runs) deps_.repo->set_status(run.id, "pending", ErrorUpdate::set(reason ? *reason : std::string("確認中止")));
	//TS 版の `${reason ? ...}` は空文字を「理由なし」とみなす
	const bool has_reason = reason && !reason->empty();
	return {true,
		service_code + ": main 版に戻しました。 確認は待ち状態に戻しています" + (has_reason ? " (理由: " + *reason + ")" : std::string()),
		deps_.repo->list_open_for_service(service_code)};
}

std::vector<ConfirmRun> ConfirmService::confirming(const std::string& service_code) {
	std::vector<ConfirmRun> runs;
	for (auto& run : deps_.repo->list_open_for_service(service_code)) {
		if (run.status == "confirming") runs.push_back(std::move(run));
	}
	return runs;
}

// ---- 仕事 (Concordia が途中で再起動しても続けられるようにする) ----

ConfirmActionResult ConfirmService::in_work(const std::string& kind, const Json& input, const std::function<ConfirmActionResult(const WorkId&)>& act) {
	const WorkId work = deps_.work ? deps_.work->open(kind, input) : WorkId();
	auto result = act(work);
	if (!work.empty() && !result.stopped) deps_.work->close(work);
	return result;
}

ConfirmActionResult ConfirmService::stopping(const std::vector<ConfirmRun>& runs) {
	return {.ok = false, .message = excubitor::kWorkStoppedText, .runs = runs, .stopped = true};
}

std::optional<ConfirmService::Resumed> ConfirmService::resume(const excubitor::Work& work) {
	const auto text = [&work](const char* key) {
		const auto found = work.input.find(key);
		return found != work.input.end() && found->is_string() ? std::optional<std::string>(found->get<std::string>()) : std::nullopt;
	};
	Resumed out;
	out.action = work.kind == excubitor::kConfirmStartWork ? "start" : work.kind == excubitor::kConfirmOkWork ? "ok" : "ng";
	if (work.kind != excubitor::kConfirmStartWork && work.kind != excubitor::kConfirmOkWork && work.kind != excubitor::kConfirmNgWork) return std::nullopt;
	out.service_code = text("service").value_or("");
	out.principal = text("principal").value_or("");
	log("confirm resumed action=" + out.action + " service=" + out.service_code);
	if (!work.touched) {
		out.result.message = "Concordia が途中で再起動しました。サービスは動かしていません。もう一度 `/confirm " + out.action + " " + out.service_code + "` を出してください";
	} else if (out.action != "start" && confirming(out.service_code).empty()) {
		//台帳まで書き終えたところで落ちた
		out.result = {.ok = true, .message = out.service_code + ": 確認の " + out.action + " は終わっています", .runs = {}};
	} else if (out.action == "start") {
		//再起動をまたぐ間に積まれた変更は、この版に入っていない
		const auto sha = text("sha").value_or("");
		auto runs = deps_.repo->list_open_for_service(out.service_code);
		std::erase_if(runs, [&sha](const ConfirmRun& run) { return run.develop_sha != sha; });
		out.result = switch_to_develop(work.id, out.service_code, sha, work.input.value("built", true), runs);
	} else if (out.action == "ok") {
		out.result = switch_to_main(work.id, out.service_code, {out.principal, text("sha").value_or(""), text("warn").value_or("")}, confirming(out.service_code));
	} else {
		out.result = switch_back(work.id, out.service_code, text("reason"), confirming(out.service_code));
	}
	if (!out.result.stopped) deps_.work->close(work.id);
	return out;
}

ConfirmService::Step ConfirmService::operate(const WorkId& work, const excubitor::WorkStep& step) {
	try {
		const auto result = deps_.work->operate(work, step);
		using excubitor::WorkEnd;
		if (result.end == WorkEnd::succeeded) return {.ok = true, .error = {}};
		return {.ok = false, .unknown = result.end != WorkEnd::failed, .error = lapilli::text::js_slice(result.reason, 0, 300), .stopped = result.end == WorkEnd::stopped};
	} catch (const std::exception& e) {
		//控えを書けない。頼みが届いているかもしれない
		log("operation outcome unknown service=" + step.code + " step=" + step.step + ": " + e.what());
		return {.ok = false, .unknown = true, .error = "頼んだ結果を控えられませんでした"};
	}
}

std::vector<ConfirmRun> ConfirmService::list() { return deps_.repo->list_open(); }

std::optional<bool> ConfirmService::running(const std::string& code) {
	try {
		return deps_.is_running ? deps_.is_running(code) : std::nullopt;
	} catch (const std::exception&) {
		return std::nullopt;
	}
}

ConfirmService::Step ConfirmService::stop(const WorkId& work, const std::string& step, const std::string& code) {
	if (!work.empty()) {
		auto result = operate(work, {step, code, excubitor::ServiceAction::stop, false});
		if (!result.ok && !result.stopped && running(code) == std::optional<bool>(false)) return {.ok = true, .error = {}};
		return result;
	}
	std::string error;
	try {
		const auto result = deps_.control(code, excubitor::ServiceAction::stop);
		if (result.ok) return {.ok = true, .error = {}};
		error = lapilli::text::js_slice(result.stderr_text.value_or("停止エラー"), 0, 300);
	} catch (const std::exception& e) {
		log("stop outcome unknown service=" + code + ": " + e.what());
		error = "Excubitor の応答が分かりません";
	}
	//止まっているサービスの停止も失敗で返る。止まっていれば、目的は果たしている
	if (running(code) == std::optional<bool>(false)) return {.ok = true, .error = {}};
	return {.ok = false, .unknown = true, .error = error};
}

ConfirmService::Step ConfirmService::start_up(const WorkId& work, const std::string& step, const std::string& code, bool built) {
	if (!work.empty()) return operate(work, {step, code, excubitor::ServiceAction::start, built});
	try {
		const auto result = deps_.control(code, excubitor::ServiceAction::start);
		if (result.ok) return {.ok = true, .error = {}};
		return {.ok = false, .error = result.stderr_text ? lapilli::text::js_slice(*result.stderr_text, 0, 300) : std::string("起動エラー")};
	} catch (const std::exception& e) {
		log("start outcome unknown service=" + code + ": " + e.what());
	}
	//頼みは届いているかもしれない。送り直さずに、今の状態を読む
	if (running(code) == std::optional<bool>(true)) return {.ok = true, .error = {}};
	return {.ok = false, .unknown = true, .error = "Excubitor の応答が分かりません"};
}

std::string ConfirmService::restored_text(bool restored) {
	return restored ? "main 版に戻しました" : "main 版にも戻せませんでした。Excubitor で起動してください";
}

ConfirmService::Step ConfirmService::rollback_to_main(const WorkId& work, const std::string& service_code) {
	//develop 版を止められなくても、main 版の起動は試す (ポートが空いていなければ Excubitor が断る)
	if (const auto stopped = stop(work, "undo-develop", develop_service_code(service_code)); !stopped.ok) {
		if (stopped.stopped) return stopped;
		log("develop 版を止められない service=" + service_code + ": " + stopped.error);
	}
	const auto started = start_up(work, "restore-main", service_code);
	if (!started.ok && !started.stopped) log("main 版への切り戻しに失敗した (手動で起動が要る) service=" + service_code + ": " + started.error);
	return started;
}

std::optional<bool> ConfirmService::wait_for_liveness(const std::string& code) {
	const auto since = deps_.now_ms ? deps_.now_ms() : shared::now_ms();
	std::optional<bool> last;
	for (int i = 0; i < kLivenessTries; ++i) {
		deps_.sleep(kLivenessInterval);
		try {
			last = deps_.is_alive ? deps_.is_alive(code, since) : std::nullopt;
		} catch (const std::exception&) {
			last = std::nullopt;
		}
		if (last && *last) return true;
	}
	//履歴が一度も付かない (プローブの対象外のサービス) なら死んだとは決めない
	return last;
}

void ConfirmService::complete_task(const ConfirmRun& run) {
	if (!deps_.complete_task) return;
	if (!run.actio_task_ref) throw std::runtime_error("Actio confirmation task migration required");
	deps_.complete_task(run.repo_name, *run.actio_task_ref);
}

ConfirmActionResult ConfirmService::fail(const std::vector<ConfirmRun>& runs, const std::string& message) {
	for (const auto& run : runs) deps_.repo->set_status(run.id, "failed", ErrorUpdate::set(message));
	log("confirm failed runs=" + std::to_string(runs.size()) + " message=" + message);
	return {false, "⚠️ " + message, runs};
}

ConfirmActionResult ConfirmService::keep_confirming(const std::vector<ConfirmRun>& runs, const std::string& message) {
	for (const auto& run : runs) deps_.repo->set_status(run.id, "confirming", ErrorUpdate::set(message));
	log("confirm step failed; still confirming runs=" + std::to_string(runs.size()) + " message=" + message);
	return {false, "⚠️ " + message, runs};
}

ConfirmActionResult ConfirmService::retryable_failure(const std::vector<ConfirmRun>& runs, const std::string& message) {
	for (const auto& run : runs) deps_.repo->set_status(run.id, "pending", ErrorUpdate::set(message));
	log("confirm attempt failed; retry remains pending runs=" + std::to_string(runs.size()) + " message=" + message);
	return {false, "⚠️ " + message, runs};
}

// ---- 管制カード ----

void sync_release_cards(control_cards::ControlCardRepository& cards, checkouts::ClaimsRepository* claims, ConfirmRunsRepository* confirms,
	const std::function<std::string()>& new_id, std::int64_t now_ms) {
	if (confirms) control_cards::sync_source_cards(cards, kConfirmPendingSource, confirm_pending_cards(confirms->list_open()), new_id, now_ms);
	if (claims) {
		if (const auto active = claims->list_active(now_ms / 1000)) {
			control_cards::sync_source_cards(cards, checkouts::kTestingConflictSource, checkouts::testing_conflict_cards(*active), new_id, now_ms);
		}
	}
}

} // namespace concordia::release
