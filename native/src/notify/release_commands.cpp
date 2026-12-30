// Domain: chat-platforms
#include "notify/release_commands.hpp"

#include "shared/text.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <limits>
#include <memory>
#include <set>

namespace concordia::notify {

using lapilli::json::Json;

namespace {

constexpr long long kReplyLimit = 1900;

std::optional<std::string> string_at(const Json& object, const char* key) {
	if (!object.is_object()) return std::nullopt;
	const auto it = object.find(key);
	if (it == object.end() || !it->is_string()) return std::nullopt;
	return it->get<std::string>();
}

//JS の真偽 (空文字・null・0・false は偽)
bool truthy(const Json& object, const char* key) {
	if (!object.is_object()) return false;
	const auto it = object.find(key);
	if (it == object.end() || it->is_null()) return false;
	if (it->is_boolean()) return it->get<bool>();
	if (it->is_string()) return !it->get<std::string>().empty();
	if (it->is_number_integer()) return it->get<std::int64_t>() != 0;
	if (it->is_number_float()) return it->get<double>() != 0.0;
	return true;
}

//サブコマンドの名前とその options
std::pair<std::string, Json> subcommand_of(const Json& options) {
	if (options.is_array()) {
		for (const auto& option : options) {
			const auto name = string_at(option, "name");
			if (!name) continue;
			const auto nested = option.find("options");
			return {*name, nested != option.end() && nested->is_array() ? *nested : Json::array()};
		}
	}
	return {"", Json::array()};
}

std::optional<std::string> option_value(const Json& options, const std::string& name) {
	if (!options.is_array()) return std::nullopt;
	for (const auto& option : options) {
		if (string_at(option, "name") == std::optional<std::string>(name)) return string_at(option, "value");
	}
	return std::nullopt;
}

Json string_option(const std::string& name, const std::string& description, bool required) {
	Json option = Json::object();
	option["type"] = 3;	//STRING
	option["name"] = name;
	option["description"] = description;
	option["required"] = required;
	return option;
}

Json subcommand(const std::string& name, const std::string& description, Json options = Json::array()) {
	Json sub = Json::object();
	sub["type"] = 1;	//SUB_COMMAND
	sub["name"] = name;
	sub["description"] = description;
	if (!options.empty()) sub["options"] = std::move(options);
	return sub;
}

//TS 版 trimDetail
std::string trim_detail(const std::string& value) {
	const auto flat = shared::clip_text(value, std::numeric_limits<std::size_t>::max());
	const auto out = lapilli::text::js_slice(flat, 0, 180);
	return out.empty() ? "-" : out;
}

const char* action_name(excubitor::ServiceAction action) { return excubitor::service_action_name(action); }

} // namespace

// ---- /confirm ----

std::string render_confirm_list(const Json& confirms) {
	if (!confirms.is_array() || confirms.empty()) return "確認待ちの変更はありません。";
	std::vector<std::string> lines = {"**確認待ち / 確認中**"};
	for (const auto& c : confirms) {
		const std::string mark = string_at(c, "status") == std::optional<std::string>("confirming") ? "🔎" : "⏳";
		const auto service = string_at(c, "service_code").value_or("(起動なし)");
		const auto number = c.is_object() && c.contains("pr_number") ? lapilli::json::stringify(c.at("pr_number")) : std::string("undefined");
		lines.push_back(mark + " " + service + " — " + string_at(c, "repo_name").value_or("") + " #" + number + " " + string_at(c, "pr_title").value_or(""));
	}
	return lapilli::text::js_slice(lapilli::text::js_join(lines, "\n"), 0, kReplyLimit);
}

std::string local_call_error(const LocalCall& call) {
	if (const auto error = string_at(call.second, "error")) return *error;
	if (const auto message = string_at(call.second, "message")) return *message;
	return "HTTP " + std::to_string(call.first);
}

std::string confirm_reply(const ConfirmCommandPorts& ports, const std::string& sub, const std::string& user_id, const Json& sub_options) {
	if (sub == "list") {
		LocalCall call;
		try {
			call = ports.list();
		} catch (const std::exception&) {
			call = {500, Json{{"error", "internal_error"}}};
		}
		if (call.first < 200 || call.first > 299) return "確認一覧の取得に失敗: " + local_call_error(call);
		return render_confirm_list(call.second.is_object() && call.second.contains("confirms") ? call.second.at("confirms") : Json::array());
	}
	if (!ports.allowed || !ports.allowed(user_id)) return "/confirm " + sub + " は、PR をマージできる人だけが使えます。";
	Json body = Json::object();
	body["service"] = option_value(sub_options, "service").value_or("");
	body["session_id"] = "discord:" + user_id;
	if (const auto reason = option_value(sub_options, "reason")) body["reason"] = *reason;
	LocalCall call;
	try {
		call = ports.action(sub, body);
	} catch (const std::exception&) {
		call = {500, Json{{"error", "internal_error"}}};
	}
	if (call.first < 200 || call.first > 299) return "/confirm " + sub + " に失敗: " + local_call_error(call);
	return lapilli::text::js_slice(string_at(call.second, "message").value_or(""), 0, kReplyLimit);
}

SlashCommand confirm_command(ConfirmCommandPorts ports) {
	SlashCommand command;
	command.name = "confirm";
	command.description = "develop に入った変更の動作確認 (起動切替 → main 反映)";
	command.options = Json::array({
		subcommand("list", "確認待ち / 確認中の一覧"),
		subcommand("start", "develop 版に切り替えて起動する", Json::array({string_option("service", "サービスコード (例 concordia)", true)})),
		subcommand("ok", "確認 OK → main に反映して main 版で起動し直す", Json::array({string_option("service", "サービスコード", true)})),
		subcommand("ng", "確認中止 → main 版に戻す",
			Json::array({string_option("service", "サービスコード", true), string_option("reason", "戻す理由", false)})),
	});
	command.defer = true;
	command.defer_public = true;
	auto shared_ports = std::make_shared<ConfirmCommandPorts>(std::move(ports));
	command.run = [shared_ports](const InteractionContext& context) {
		const auto [sub, options] = subcommand_of(context.options);
		return InteractionReply{confirm_reply(*shared_ports, sub, context.user_id, options), false, Json::array()};
	};
	command.post = [shared_ports](const InteractionContext& context, std::function<void()> job) {
		//一覧はすぐ答える。起動・停止を伴う操作は確認の列に積む
		if (subcommand_of(context.options).first == "list" || !shared_ports->allowed || !shared_ports->allowed(context.user_id) || !shared_ports->post) {
			job();
			return true;
		}
		return shared_ports->post(std::move(job));
	};
	return command;
}

// ---- /ex-run・/ex-reboot ----

std::vector<excubitor::ProjectComponent> control_targets(const excubitor::Project& project, excubitor::ServiceAction action) {
	static const std::set<std::string> kControllable = {"node", "dev-process-md", "app", "docker-compose", "docker"};
	static const std::set<std::string> kRunning = {"running", "healthy"};
	std::vector<excubitor::ProjectComponent> out;
	for (const auto& component : project.components) {
		if (component.disabled || component.monitor_only) continue;
		if (kControllable.count(component.runtime.value_or("")) == 0) continue;
		if (action != excubitor::ServiceAction::restart && kRunning.count(component.state.value_or("")) > 0) continue;
		out.push_back(component);
	}
	std::stable_partition(out.begin(), out.end(), [](const excubitor::ProjectComponent& c) { return c.code != "concordia"; });
	return out;
}

std::optional<excubitor::Project> find_project(const std::vector<excubitor::Project>& projects, const std::string& value) {
	const auto lowered = lapilli::text::ascii_lower(value);
	//TS 版はキャッシュに入れるときに project_code の localeCompare で並べ、先に当たったものを返す。
	//ここでは大文字小文字を同じに見た並び (同じなら元の文字の並び) で近づける (ASCII の名前では同じ順になる)
	std::vector<const excubitor::Project*> sorted;
	for (const auto& project : projects) sorted.push_back(&project);
	std::stable_sort(sorted.begin(), sorted.end(), [](const excubitor::Project* a, const excubitor::Project* b) {
		const auto la = lapilli::text::ascii_lower(a->project_code);
		const auto lb = lapilli::text::ascii_lower(b->project_code);
		return la != lb ? la < lb : a->project_code > b->project_code;
	});
	for (const auto* entry : sorted) {
		const auto& project = *entry;
		if (lapilli::text::ascii_lower(project.project_code) == lowered || lapilli::text::ascii_lower(project.project_name) == lowered) return project;
	}
	return std::nullopt;
}

ExControlResult parse_ex_control(int status, const std::string& body) {
	ExControlResult result;
	const bool http_ok = status >= 200 && status <= 299;
	Json json = Json::object();
	if (body.empty()) {
		json["ok"] = http_ok;
	} else if (auto parsed = lapilli::json::try_parse(body); parsed && parsed->is_object()) {
		json = std::move(*parsed);
	} else {
		//TS 版は JSON.parse で落ちた (その場合は結果の行が出ない)。C++ 版は失敗の行にする
		json["ok"] = false;
		json["error"] = "invalid json (HTTP " + std::to_string(status) + ")";
	}
	if (!http_ok && !truthy(json, "error")) json["error"] = "HTTP " + std::to_string(status);
	result.ok = truthy(json, "ok");
	result.stdout_text = string_at(json, "stdout");
	result.stderr_text = string_at(json, "stderr");
	result.command = string_at(json, "command");
	result.error = string_at(json, "error");
	return result;
}

std::string format_control_summary(const std::string& title, const std::vector<std::pair<std::string, ExControlResult>>& results) {
	std::vector<std::string> lines = {title};
	const auto pick = [](std::initializer_list<const std::optional<std::string>*> values, const char* fallback) {
		for (const auto* value : values) {
			if (*value && !(*value)->empty()) return **value;
		}
		return std::string(fallback);
	};
	for (const auto& [code, result] : results) {
		const auto detail = result.ok ? trim_detail(pick({&result.stdout_text, &result.command}, "ok"))
									  : trim_detail(pick({&result.error, &result.stderr_text, &result.stdout_text}, "failed"));
		lines.push_back(std::string(result.ok ? "OK" : "NG") + " `" + code + "`: " + detail);
	}
	return lapilli::text::js_slice(lapilli::text::js_join(lines, "\n"), 0, kReplyLimit);
}

namespace {

//仕事の中の段の名前。順番は控えた一覧と同じなので、続きでも変わらない
ExControlResult control_one(const ExCommandPorts& ports, const std::string& work, std::size_t index, const std::string& code, excubitor::ServiceAction action) {
	ExControlResult out;
	try {
		if (work.empty()) return ports.control(code, action);
		const auto result = ports.work->operate(work, {.step = "target-" + std::to_string(index + 1), .code = code, .action = action});
		out.ok = result.end == excubitor::WorkEnd::succeeded;
		out.stopped = result.end == excubitor::WorkEnd::stopped;
		if (out.ok) out.stdout_text = result.outcome;
		else out.error = result.reason;
	} catch (const std::exception& error) {
		out.error = error.what();
	}
	return out;
}

//順に頼み、結果の文を返す。止まる途中で抜けたら nullopt (仕事は閉じない)
std::optional<std::string> control_all(const ExCommandPorts& ports, const std::string& work, excubitor::ServiceAction action, const std::string& project,
	const std::vector<std::string>& codes) {
	std::vector<std::pair<std::string, ExControlResult>> results;
	std::size_t failed = 0;
	for (std::size_t index = 0; index < codes.size(); ++index) {
		auto result = control_one(ports, work, index, codes[index], action);
		if (result.stopped) return std::nullopt;
		if (!result.ok) ++failed;
		results.emplace_back(codes[index], std::move(result));
	}
	if (!work.empty()) ports.work->close(work);
	const std::string name = action_name(action);
	const auto title = failed == 0 ? "Ex " + name + " requested for `" + project + "`."
								   : "Ex " + name + " completed with " + std::to_string(failed) + " failure(s) for `" + project + "`.";
	return format_control_summary(title, results);
}

} // namespace

std::string ex_reply(const ExCommandPorts& ports, excubitor::ServiceAction action, const std::string& project_code,
	const std::function<void(const std::string&)>& edit, const std::string& channel_id) {
	const std::string name = action_name(action);
	std::vector<excubitor::Project> projects;
	try {
		projects = ports.projects();
	} catch (const std::exception& error) {
		if (ports.log) ports.log(std::string("excubitor project list failed: ") + error.what());
	}
	const auto project = find_project(projects, project_code);
	if (!project) return "Ex " + name + " failed: project `" + project_code + "` was not found.";
	const auto targets = control_targets(*project, action);
	if (targets.empty()) return "Ex " + name + ": no controllable components in `" + project->project_code + "`.";
	std::vector<std::string> codes;
	for (const auto& target : targets) codes.push_back("`" + target.code + "`");
	if (ports.log) ports.log("ex-" + std::string(action == excubitor::ServiceAction::restart ? "reboot" : "run") + " execute project=" + project->project_code +
		" action=" + name);
	if (edit) edit("Ex " + name + " queued for `" + project->project_code + "`: " + lapilli::text::js_join(codes, ", "));
	std::vector<std::string> plain;
	for (const auto& target : targets) plain.push_back(target.code);
	std::string work;
	if (ports.work) {
		work = ports.work->open(action == excubitor::ServiceAction::restart ? excubitor::kExRebootWork : excubitor::kExRunWork,
			Json{{"project", project->project_code}, {"codes", plain}, {"channel", channel_id}});
	}
	return control_all(ports, work, action, project->project_code, plain).value_or(excubitor::kWorkStoppedText);
}

std::optional<ResumedEx> resume_ex(const ExCommandPorts& ports, const excubitor::Work& work) {
	const bool reboot = work.kind == excubitor::kExRebootWork;
	if (!reboot && work.kind != excubitor::kExRunWork) return std::nullopt;
	std::vector<std::string> codes;
	if (const auto list = work.input.find("codes"); list != work.input.end() && list->is_array()) {
		for (const auto& code : *list) {
			if (code.is_string()) codes.push_back(code.get<std::string>());
		}
	}
	const auto action = reboot ? excubitor::ServiceAction::restart : excubitor::ServiceAction::start;
	return ResumedEx{string_at(work.input, "channel").value_or(""),
		control_all(ports, work.id, action, string_at(work.input, "project").value_or(""), codes).value_or("")};
}

namespace {

SlashCommand ex_command(const std::string& name, excubitor::ServiceAction action, const std::string& description, ExCommandPorts ports) {
	SlashCommand command;
	command.name = name;
	command.description = description;
	command.options = Json::array({string_option("project", "Excubitor dashboard project", true)});
	command.defer = true;
	command.defer_public = true;
	auto shared_ports = std::make_shared<ExCommandPorts>(std::move(ports));
	command.guard = [shared_ports](const InteractionContext& context) -> std::optional<InteractionReply> {
		if (shared_ports->allowed && shared_ports->allowed(context.user_id)) return std::nullopt;
		return InteractionReply{std::string(kOwnerOnlyReply), true, Json::array()};
	};
	command.run = [shared_ports, action](const InteractionContext& context) {
		const auto code = lapilli::text::js_trim(option_value(context.options, "project").value_or(""));
		return InteractionReply{ex_reply(*shared_ports, action, code, context.edit, context.channel_id), false, Json::array()};
	};
	command.post = [shared_ports](const InteractionContext&, std::function<void()> job) {
		if (!shared_ports->post) {
			job();
			return true;
		}
		return shared_ports->post(std::move(job));
	};
	return command;
}

} // namespace

SlashCommand ex_run_command(ExCommandPorts ports) {
	return ex_command("ex-run", excubitor::ServiceAction::start, "Start an Excubitor dashboard project", std::move(ports));
}

SlashCommand ex_reboot_command(ExCommandPorts ports) {
	return ex_command("ex-reboot", excubitor::ServiceAction::restart, "Restart an Excubitor dashboard project", std::move(ports));
}

} // namespace concordia::notify
