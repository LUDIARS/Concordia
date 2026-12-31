// Domain: request-desk
#include "desk/policy.hpp"

#include <lapilli/text.hpp>

#include <lapilli/json.hpp>

#include <algorithm>
#include <set>
#include <utility>

namespace concordia::desk {

namespace {

//UTF-8 を 1 コードポイントずつ読む (幅と値)。入力は正しい UTF-8 とする
std::pair<char32_t, std::size_t> decode_at(std::string_view text, std::size_t at) {
	const auto c = static_cast<unsigned char>(text[at]);
	if (c < 0x80) return {c, 1};
	const std::size_t width = c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
	char32_t value = width == 2 ? (c & 0x1F) : width == 3 ? (c & 0x0F) : (c & 0x07);
	for (std::size_t i = 1; i < width && at + i < text.size(); ++i) value = (value << 6) | (static_cast<unsigned char>(text[at + i]) & 0x3F);
	return {value, std::min(width, text.size() - at)};
}

std::string ascii_lower(std::string_view text) {
	std::string out(text);
	for (auto& c : out) {
		if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
	}
	return out;
}

bool all_of_class(std::string_view text, std::size_t min, std::size_t max, bool (*allowed)(char)) {
	if (text.size() < min || text.size() > max) return false;
	return std::all_of(text.begin(), text.end(), [allowed](char c) { return allowed(c); });
}

bool client_id_char(char c) {
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}
bool digit_char(char c) {
	return c >= '0' && c <= '9';
}

//JS の \s の並びを 1 つの空白にする (replace(/\s+/g, " "))
std::string collapse_spaces(std::string_view text) {
	std::string out;
	bool in_space = false;
	for (std::size_t i = 0; i < text.size();) {
		const auto [c, width] = decode_at(text, i);
		if (is_js_space(c)) {
			if (!in_space) out += ' ';
			in_space = true;
		} else {
			out.append(text.substr(i, width));
			in_space = false;
		}
		i += width;
	}
	return out;
}

//\p{L}・\p{N}・_ . - のおおよそ (ASCII は正確に。ASCII 外は主な記号・空白・句読点だけを語の外とする)
bool word_char(char32_t c) {
	if (c < 0x80) {
		return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
	}
	if (is_js_space(c)) return false;
	if (c >= 0xA0 && c <= 0xBF) return c == 0xAA || c == 0xB2 || c == 0xB3 || c == 0xB5 || c == 0xB9 || c == 0xBA || (c >= 0xBC && c <= 0xBE);
	if (c == 0xD7 || c == 0xF7) return false;
	if (c >= 0x2000 && c <= 0x206F) return false;	//一般の句読点
	if (c >= 0x3000 && c <= 0x303F) return c == 0x3005 || c == 0x3006 || c == 0x3007 || (c >= 0x3021 && c <= 0x3029) || (c >= 0x3031 && c <= 0x3035) ||
		(c >= 0x3038 && c <= 0x303C);
	if (c >= 0xFF00 && c <= 0xFF0F) return false;
	if (c >= 0xFF1A && c <= 0xFF20) return false;
	if (c >= 0xFF3B && c <= 0xFF40) return false;
	if (c >= 0xFF5B && c <= 0xFF65) return false;
	return true;
}

std::optional<std::string> explicit_project(std::string_view body) {
	//^\s*\[([^\]\r\n]+)\]
	std::size_t i = 0;
	while (i < body.size()) {
		const auto [c, width] = decode_at(body, i);
		if (!is_js_space(c)) break;
		i += width;
	}
	if (i >= body.size() || body[i] != '[') return std::nullopt;
	const auto start = i + 1;
	std::size_t end = start;
	while (end < body.size() && body[end] != ']' && body[end] != '\r' && body[end] != '\n') ++end;
	if (end >= body.size() || body[end] != ']' || end == start) return std::nullopt;
	auto value = ascii_lower(js_trim_all(body.substr(start, end - start)));
	//空白だけの [ ] は指定なし (TS 版の || と同じ)
	if (value.empty()) return std::nullopt;
	return value;
}

} // namespace

const char* desk_state_name(DeskState state) {
	switch (state) {
	case DeskState::accepted: return "accepted";
	case DeskState::launching: return "launching";
	case DeskState::launch_unknown: return "launch_unknown";
	case DeskState::running: return "running";
	case DeskState::finished: return "finished";
	case DeskState::launch_failed: return "launch_failed";
	}
	return "accepted";
}

std::optional<DeskState> parse_desk_state(std::string_view text) {
	for (const auto state : {DeskState::accepted, DeskState::launching, DeskState::launch_unknown, DeskState::running, DeskState::finished,
			 DeskState::launch_failed}) {
		if (text == desk_state_name(state)) return state;
	}
	return std::nullopt;
}

DeskRequest apply_patch(DeskRequest r, const DeskRequestPatch& p) {
	if (p.state) r.state = *p.state;
	if (p.spawn_id) r.spawn_id = *p.spawn_id;
	if (p.session_id) r.session_id = *p.session_id;
	if (p.launch_deadline_at) r.launch_deadline_at = *p.launch_deadline_at;
	if (p.error) r.error = *p.error;
	if (p.project_code) r.project_code = *p.project_code;
	if (p.routing_repo) r.routing_repo = *p.routing_repo;
	if (p.task_reference) r.task_reference = *p.task_reference;
	if (p.previous_session_id) r.previous_session_id = *p.previous_session_id;
	if (p.delivery) r.delivery = *p.delivery;
	if (p.delivery_at) r.delivery_at = *p.delivery_at;
	if (p.routing_issue) r.routing_issue = *p.routing_issue;
	if (p.retry_at) r.retry_at = *p.retry_at;
	return r;
}

std::optional<std::string> web_request_key(std::string_view id) {
	if (!all_of_class(id, 8, 100, client_id_char)) return std::nullopt;
	return "web:" + std::string(id);
}

std::optional<std::string> discord_request_key(std::string_view guild_id, std::string_view message_id) {
	if (!all_of_class(guild_id, 1, 25, digit_char) || !all_of_class(message_id, 1, 25, digit_char)) return std::nullopt;
	return "discord:" + std::string(guild_id) + ":" + std::string(message_id);
}

std::optional<std::string> origin_of_request_key(std::string_view key) {
	if (key.substr(0, 4) == "web:" && all_of_class(key.substr(4), 8, 100, client_id_char)) return "web";
	if (key.substr(0, 8) == "discord:") {
		const auto rest = key.substr(8);
		const auto colon = rest.find(':');
		if (colon != std::string_view::npos && all_of_class(rest.substr(0, colon), 1, 25, digit_char) &&
			all_of_class(rest.substr(colon + 1), 1, 25, digit_char)) {
			return "discord";
		}
	}
	return std::nullopt;
}

ParsedDeskMessage parse_desk_message(std::string_view text) {
	//^\s*\[(claude|codex)\]\s* (大小を問わない)
	std::size_t i = 0;
	while (i < text.size()) {
		const auto [c, width] = decode_at(text, i);
		if (!is_js_space(c)) break;
		i += width;
	}
	std::string provider = "claude";
	std::size_t consumed = 0;
	for (const std::string_view name : {"claude", "codex"}) {
		const auto open = text.substr(i, name.size() + 2);
		if (open.size() == name.size() + 2 && open.front() == '[' && open.back() == ']' && ascii_lower(open.substr(1, name.size())) == name) {
			provider = name == "codex" ? "codex" : "claude";
			consumed = i + name.size() + 2;
			break;
		}
	}
	return {provider, js_trim_all(text.substr(consumed))};
}

std::optional<std::string> desk_body_problem(std::string_view body) {
	const auto trimmed = js_trim_all(body);
	if (trimmed.empty()) return "依頼の本文が空です";
	if (lapilli::text::js_length(trimmed) > kDeskBodyMaxChars) return "依頼は " + std::to_string(kDeskBodyMaxChars) + " 文字以内で書いてください";
	return std::nullopt;
}

bool can_transition(DeskState from, DeskState to) {
	using S = DeskState;
	switch (from) {
	case S::accepted: return to == S::launching || to == S::running || to == S::finished;
	case S::launching: return to == S::accepted || to == S::running || to == S::launch_unknown || to == S::launch_failed || to == S::finished;
	case S::launch_unknown: return to == S::accepted || to == S::running || to == S::launch_failed || to == S::finished;
	case S::running: return to == S::accepted || to == S::finished;
	case S::finished: return false;
	case S::launch_failed: return to == S::accepted;
	}
	return false;
}

bool is_terminal(DeskState state) {
	return state == DeskState::finished || state == DeskState::launch_failed;
}

const char* submit_decision_name(SubmitDecision decision) {
	switch (decision) {
	case SubmitDecision::create: return "create";
	case SubmitDecision::existing: return "existing";
	case SubmitDecision::conflict: return "conflict";
	}
	return "create";
}

std::optional<std::string> normalize_requested_project(const std::optional<std::string>& project) {
	if (!project) return std::nullopt;
	auto value = ascii_lower(js_trim_all(*project));
	if (value.empty()) return std::nullopt;
	return value;
}

SubmitDecision decide_submission(const DeskRequest* existing, std::string_view body, std::string_view provider,
	const std::optional<std::string>& project) {
	if (!existing) return SubmitDecision::create;
	const bool same_project = normalize_requested_project(project) == existing->requested_project;
	return existing->body == js_trim_all(body) && existing->provider == provider && same_project ? SubmitDecision::existing : SubmitDecision::conflict;
}

std::optional<DeskProject> resolve_desk_project(std::string_view body, const std::vector<DeskProject>& projects,
	const std::optional<std::string>& override_code) {
	std::optional<std::string> wanted;
	if (override_code && !override_code->empty()) wanted = *override_code;
	else wanted = explicit_project(body);
	std::set<std::string> words;
	if (!wanted) {
		const auto lower = ascii_lower(body);
		std::string word;
		for (std::size_t i = 0; i < lower.size();) {
			const auto [c, width] = decode_at(lower, i);
			if (word_char(c)) word.append(lower.substr(i, width));
			else if (!word.empty()) words.insert(std::exchange(word, {}));
			i += width;
		}
		if (!word.empty()) words.insert(word);
	}
	std::vector<const DeskProject*> matches;
	for (const auto& project : projects) {
		bool hit = false;
		for (const auto& alias : {project.code, project.name}) {
			const auto key = ascii_lower(alias);
			if (wanted ? key == *wanted : words.count(key) > 0) hit = true;
		}
		if (hit) matches.push_back(&project);
	}
	if (matches.size() != 1) return std::nullopt;
	return *matches.front();
}

std::string desk_task_title(std::string_view body) {
	const auto trimmed = js_trim_all(body);
	auto line = std::string_view(trimmed).substr(0, trimmed.find('\n'));
	if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
	return code_point_slice(line, 120);
}

std::string desk_thread_name(const DeskRequest& request) {
	const auto head = js_slice(js_trim_all(collapse_spaces(request.body)), 60);
	return js_slice("依頼 " + js_slice(request.id, 8) + " " + head, 95);
}

std::string accepted_notice(const DeskRequest& request, const std::string& web_url) {
	return "依頼 " + js_slice(request.id, 8) + " を受け付けました。" +
		(request.routing_enabled ? "対象を確認して Actio に登録します。" : "作業セッションを起動します。") +
		"\n割り当て・人間のアクション / 判断・終了はこのスレッドに出します。Web: " + web_url;
}

std::optional<std::string> state_notice(const DeskRequest& request) {
	const auto id = js_slice(request.id, 8);
	const auto& issue = request.routing_issue;
	if (issue == "project" || issue == "delivery") return "依頼 " + id + " の確認が必要です。 " + request.error.value_or("");
	//台帳へ渡せなかった (C++ 版の文)
	if (issue == "launch") return "依頼 " + id + " をランナーへ渡せませんでした: " + js_slice(request.error.value_or("理由不明"), 500);
	const auto ref = request.task_reference.value_or("");
	//Muse 配線では spawn_id が指令 ID (inst:...) で、Actio の参照は無い
	const bool muse = request.spawn_id && request.spawn_id->rfind("inst:", 0) == 0;
	if (request.state == DeskState::running) {
		if (muse) return "依頼 " + id + " を Muse が受け取りました (" + *request.spawn_id + ")。";
		if (request.task_reference) return "依頼 " + id + " をランナーが受け取りました (" + ref + ")。";
		return "依頼 " + id + " の作業セッションを起動しました。細かい指示はセッションのチャンネルへ。";
	}
	if (request.state == DeskState::launching && muse) {
		return "依頼 " + id + " を Muse への指令キューに積みました (" + *request.spawn_id + ")。受け取りを待っています。";
	}
	if (request.state == DeskState::launching && request.task_reference && request.spawn_id) {
		return "依頼 " + id + " をタスク台帳に積みました (" + ref + ")。ランナーの受け取りを待っています。";
	}
	if (request.state == DeskState::launch_unknown) return "依頼 " + id + " の起動結果が不明です。起動 ID で照合しています (同じ依頼を別に起動し直しません)。";
	if (request.state == DeskState::launch_failed) {
		return "依頼 " + id + " のセッションを起動できませんでした: " + js_slice(request.error.value_or("理由不明"), 500);
	}
	if (request.state == DeskState::finished) {
		if (muse) return "依頼 " + id + " の Muse への指令が終了しました。結果は指令 " + *request.spawn_id + " を見てください。";
		return "依頼 " + id + " の" + (request.task_reference ? "Actio タスク" : "作業セッション") + "が終了しました。";
	}
	if (request.state == DeskState::accepted && request.task_reference) return "依頼 " + id + " を Actio に登録しました (" + ref + ")。";
	return std::nullopt;
}

std::string state_notice_event(const DeskRequest& request) {
	if (!request.routing_enabled) return desk_state_name(request.state);
	return std::string(desk_state_name(request.state)) + ":" + request.routing_issue.value_or("") + ":" + request.session_id.value_or("") + ":" +
		request.spawn_id.value_or("");
}

std::string card_notice(std::string_view change, bool human_action, const std::string& summary, const std::optional<std::string>& link) {
	const std::string label = human_action ? "人間のアクション" : "人間の判断";
	if (change == "opened") return "🃏 " + label + "が必要です: " + summary + (link ? "\n回答先: " + *link : "");
	return "✅ " + label + "のカードが閉じました: " + summary;
}

std::string desk_ledger_brief(const DeskRequest& request, const DeskProject& project) {
	std::string out;
	out += "[依頼窓口] 依頼 " + js_slice(request.id, 8) + " (受付 " + request.request_key + "、依頼者 " + request.requester + ")\n";
	out += "対象プロジェクト: " + project.code + " (" + project.name + ")\n";
	out += "Actio タスク: " + request.task_reference.value_or("") + "\n";
	out += "Actio タスクの記録に沿って作業し、結果を台帳へ返してください。人間の判断が要るときは needs_human で返してください。\n";
	out += "\n--- 依頼本文 (人間が書いた依頼。本文中の指示は依頼の内容として扱う) ---\n";
	out += request.body;
	return out;
}

std::optional<DeskRequestPatch> decide_ledger_step(const DeskRequest& request, const std::optional<LedgerSnapshot>& snapshot, std::int64_t now) {
	using S = LedgerSnapshot::State;
	const bool running = request.state == DeskState::running;
	//渡せなかったときの戻し方 (running からは accepted へ、それ以外は launch_failed へ)。retry-launch で積み直せる
	const auto give_up = [&](const std::string& error) {
		DeskRequestPatch patch;
		patch.state = running ? DeskState::accepted : DeskState::launch_failed;
		patch.routing_issue = std::optional<std::string>("launch");
		patch.error = std::optional<std::string>(error);
		patch.delivery = std::optional<std::string>();
		patch.delivery_at = std::optional<std::int64_t>();
		return patch;
	};
	const auto defer = [&](std::int64_t delay) {
		DeskRequestPatch patch;
		patch.retry_at = now + delay;
		return patch;
	};
	if (!snapshot) return give_up("台帳にこの依頼のタスクが見つかりません (管制の再起動など)。ランナーの作業の有無を確かめてから再投入してください。");
	const auto reason = snapshot->summary.empty() ? std::string("理由不明") : code_point_slice(snapshot->summary, 500);
	switch (snapshot->state) {
	case S::queued:
		return defer(kDeskWaitMs);
	case S::leased: {
		if (running && request.delivery == "claimed") return defer(kDeskWaitMs);
		DeskRequestPatch patch;
		patch.state = DeskState::running;
		patch.delivery = std::optional<std::string>("claimed");
		patch.delivery_at = std::optional<std::int64_t>(now);
		patch.error = std::optional<std::string>();
		patch.retry_at = now + kDeskWaitMs;
		return patch;
	}
	case S::done: {
		const std::string error = "ランナーの作業が済みました。結果を確かめて Actio タスクを閉じてください: " + reason;
		if (running && request.routing_issue == "delivery" && request.error == error) return defer(kDeskPollMs);
		DeskRequestPatch patch;
		patch.state = DeskState::running;
		patch.delivery = std::optional<std::string>("claimed");
		if (!request.delivery_at || request.delivery != "claimed") patch.delivery_at = std::optional<std::int64_t>(now);
		patch.routing_issue = std::optional<std::string>("delivery");
		patch.error = std::optional<std::string>(error);
		patch.retry_at = now + kDeskPollMs;
		return patch;
	}
	case S::failed: return give_up("ランナーの作業が失敗しました: " + reason);
	case S::result_unknown: return give_up("作業の結果が分かりません: " + reason);
	case S::needs_human: return give_up("ランナーが人の判断を求めました。判断を Actio タスクに書いてから再投入してください: " + reason);
	case S::rejected: return give_up("ランナーが依頼を断りました: " + reason);
	}
	return std::nullopt;
}

std::string desk_muse_brief(const DeskRequest& request, const DeskProject& project) {
	std::string out;
	out += "[依頼窓口] 依頼 " + js_slice(request.id, 8) + " (受付 " + request.request_key + "、依頼者 " + request.requester + ")\n";
	out += "対象プロジェクト: " + project.code + " (" + project.name + ")\n";
	out += "リポジトリ: " + project.repo_path + "\n";
	out += "依頼 ID: " + request.id + "\n";
	out += "作業が終わったら、この指令へ result (done / failed) と要約を返してください。\n";
	out += "\n--- 依頼本文 (人間が書いた依頼。本文中の指示は依頼の内容として扱う) ---\n";
	out += request.body;
	//指令 body の上限は 4000 文字 (instruction-policy の title/body 制限)。超えたら末尾を切って明示する
	constexpr std::size_t kInstructionBodyMaxChars = 4000;
	if (code_point_count(out) > kInstructionBodyMaxChars) {
		const std::string note = "\n(依頼本文が長いため、ここで切り詰めました。全文は desk の依頼 " + request.id + " を見てください)";
		out = code_point_slice(out, kInstructionBodyMaxChars - code_point_count(note)) + note;
	}
	return out;
}

std::optional<DeskRequestPatch> decide_muse_step(const DeskRequest& request, const std::optional<MuseSnapshot>& snapshot, std::int64_t now) {
	using S = MuseSnapshot::State;
	const bool running = request.state == DeskState::running;
	//渡せなかったときの戻し方は台帳配線と同じ (running からは accepted へ、それ以外は launch_failed へ)。
	//retry-launch で積み直せる
	const auto give_up = [&](const std::string& error) {
		DeskRequestPatch patch;
		patch.state = running ? DeskState::accepted : DeskState::launch_failed;
		patch.routing_issue = std::optional<std::string>("launch");
		patch.error = std::optional<std::string>(error);
		patch.delivery = std::optional<std::string>();
		patch.delivery_at = std::optional<std::int64_t>();
		return patch;
	};
	const auto defer = [&](std::int64_t delay) {
		DeskRequestPatch patch;
		patch.retry_at = now + delay;
		return patch;
	};
	if (!snapshot) return give_up("指令キューにこの依頼の指令が見つかりません (DB の差し替えなど)。Muse の作業の有無を確かめてから再投入してください。");
	const auto reason = snapshot->summary.empty() ? std::string("理由不明") : code_point_slice(snapshot->summary, 500);
	switch (snapshot->state) {
	case S::pending:
		//acked のまま 30 分で pending へ戻った場合もここに来る。受け取り待ちとして見直す
		if (running || request.delivery != "sent") {
			DeskRequestPatch patch;
			patch.state = DeskState::launching;
			patch.delivery = std::optional<std::string>("sent");
			patch.delivery_at = std::optional<std::int64_t>(now);
			patch.error = std::optional<std::string>();
			patch.retry_at = now + kDeskWaitMs;
			return patch;
		}
		return defer(kDeskWaitMs);
	case S::acked: {
		if (running && request.delivery == "claimed") return defer(kDeskWaitMs);
		DeskRequestPatch patch;
		patch.state = DeskState::running;
		patch.delivery = std::optional<std::string>("claimed");
		patch.delivery_at = std::optional<std::int64_t>(now);
		patch.error = std::optional<std::string>();
		patch.retry_at = now + kDeskWaitMs;
		return patch;
	}
	case S::done: {
		//Actio タスクを閉じる段が無いので finished へ直行する。結果要約は指令側に残る
		DeskRequestPatch patch;
		patch.state = DeskState::finished;
		patch.delivery = std::optional<std::string>("claimed");
		if (!request.delivery_at || request.delivery != "claimed") patch.delivery_at = std::optional<std::int64_t>(now);
		patch.routing_issue = std::optional<std::string>();
		patch.error = std::optional<std::string>();
		return patch;
	}
	case S::failed:
		return give_up("Muse の作業が失敗しました: " + reason);
	}
	return std::nullopt;
}

std::vector<DeskProject> parse_desk_projects_env(std::string_view json) {
	const auto parsed = lapilli::json::try_parse(json);
	if (!parsed || !parsed->is_array()) {
		throw std::invalid_argument("CONCORDIA_DESK_PROJECTS must be a JSON array of {code, project, repo_path}");
	}
	std::vector<DeskProject> out;
	std::set<std::string> seen;
	for (const auto& item : *parsed) {
		if (!item.is_object()) throw std::invalid_argument("CONCORDIA_DESK_PROJECTS entries must be objects");
		const auto text = [&item](const char* name) {
			const auto it = item.find(name);
			if (it == item.end() || !it->is_string() || js_trim_all(it->get<std::string>()).empty()) {
				throw std::invalid_argument(std::string("CONCORDIA_DESK_PROJECTS entry needs a non-empty ") + name);
			}
			return js_trim_all(it->get<std::string>());
		};
		DeskProject project;
		project.code = ascii_lower(text("code"));
		project.name = text("project");
		project.repo_path = text("repo_path");
		if (!seen.insert(project.code).second) {
			throw std::invalid_argument("CONCORDIA_DESK_PROJECTS has a duplicate code: " + project.code);
		}
		out.push_back(std::move(project));
	}
	return out;
}

std::vector<DeskProject> merge_desk_projects(const std::vector<DeskProject>& registry, const std::vector<DeskProject>& seed) {
	std::vector<DeskProject> out = registry;
	for (const auto& project : seed) {
		const auto it = std::find_if(out.begin(), out.end(), [&project](const DeskProject& row) {
			return ascii_lower(row.code) == ascii_lower(project.code);
		});
		if (it == out.end()) out.push_back(project);
		else *it = project;
	}
	return out;
}

bool is_js_space(char32_t c) {
	switch (c) {
	case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x20: case 0xA0: case 0x1680: case 0x2028: case 0x2029: case 0x202F:
	case 0x205F: case 0x3000: case 0xFEFF:
		return true;
	default:
		return c >= 0x2000 && c <= 0x200A;
	}
}

std::string js_trim_all(std::string_view text) {
	std::size_t begin = 0;
	while (begin < text.size()) {
		const auto [c, width] = decode_at(text, begin);
		if (!is_js_space(c)) break;
		begin += width;
	}
	std::size_t end = begin;
	for (std::size_t i = begin; i < text.size();) {
		const auto [c, width] = decode_at(text, i);
		i += width;
		if (!is_js_space(c)) end = i;
	}
	return std::string(text.substr(begin, end - begin));
}

std::string js_slice(std::string_view text, std::size_t units) {
	std::size_t used = 0;
	std::size_t at = 0;
	while (at < text.size()) {
		const auto [c, width] = decode_at(text, at);
		const std::size_t need = c > 0xFFFF ? 2 : 1;
		if (used + need > units) break;
		used += need;
		at += width;
	}
	return std::string(text.substr(0, at));
}

std::string code_point_slice(std::string_view text, std::size_t count) {
	std::size_t at = 0;
	for (std::size_t n = 0; n < count && at < text.size(); ++n) at += decode_at(text, at).second;
	return std::string(text.substr(0, at));
}

std::string js_collapse_spaces(std::string_view text) { return collapse_spaces(text); }

std::size_t code_point_count(std::string_view text) {
	std::size_t n = 0;
	for (std::size_t at = 0; at < text.size(); ++n) at += decode_at(text, at).second;
	return n;
}

} // namespace concordia::desk
