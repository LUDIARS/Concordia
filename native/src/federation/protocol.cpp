#include "federation/protocol.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <cmath>
#include <set>
#include <stdexcept>

namespace concordia::federation {

namespace {

using lapilli::Json;

constexpr std::size_t kMaxDetail = 120;
constexpr double kMaxSafeInteger = 9007199254740991.0;

struct FrameError : std::runtime_error {
	using std::runtime_error::runtime_error;
};

[[noreturn]] void fail(const std::string& message) { throw FrameError(message); }

std::string clamp_detail(const std::string& detail) {
	if (lapilli::text::js_length(detail) <= kMaxDetail) return detail;
	return lapilli::text::js_slice(detail, 0, static_cast<long long>(kMaxDetail)) + "…";
}

//JS の数値として整数か (1.0 も整数)
std::optional<std::int64_t> as_integer(const Json& value) {
	if (value.is_number_integer()) return value.get<std::int64_t>();
	if (value.is_number_unsigned()) {
		const auto u = value.get<std::uint64_t>();
		if (u > static_cast<std::uint64_t>(kMaxSafeInteger)) return std::nullopt;
		return static_cast<std::int64_t>(u);
	}
	if (value.is_number_float()) {
		const double d = value.get<double>();
		if (!std::isfinite(d) || std::floor(d) != d || std::fabs(d) > kMaxSafeInteger) return std::nullopt;
		return static_cast<std::int64_t>(d);
	}
	return std::nullopt;
}

//フィールドを読む。passthrough (余分なキーは読まない) と strict (余分なキーで失敗) を選べる
class Reader {
public:
	Reader(const Json& object, std::string path) : object_(object), path_(std::move(path)) {
		if (!object_.is_object()) fail(path_ + ": object expected");
	}

	void strict(const std::set<std::string>& allowed) const {
		for (const auto& item : object_.items()) {
			if (!allowed.count(item.key())) fail(path_ + ": unrecognized key " + item.key());
		}
	}

	const Json* find(const std::string& key) const {
		const auto it = object_.find(key);
		return it == object_.end() ? nullptr : &*it;
	}

	const Json& need(const std::string& key) const {
		const Json* value = find(key);
		if (!value) fail(at(key) + ": required");
		return *value;
	}

	std::string string(const std::string& key, std::size_t min, std::size_t max) const { return string_of(need(key), at(key), min, max); }

	std::optional<std::string> optional_string(const std::string& key, std::size_t max) const {
		const Json* value = find(key);
		if (!value) return std::nullopt;
		return string_of(*value, at(key), 0, max);
	}

	std::int64_t integer(const std::string& key, std::int64_t min, std::int64_t max) const {
		const auto value = as_integer(need(key));
		if (!value || *value < min || *value > max) fail(at(key) + ": integer out of range");
		return *value;
	}

	bool boolean(const std::string& key) const {
		const Json& value = need(key);
		if (!value.is_boolean()) fail(at(key) + ": boolean expected");
		return value.get<bool>();
	}

	template <typename E, typename P>
	E enumeration(const std::string& key, P parse) const {
		const auto text = string(key, 0, 200);
		const auto value = parse(text);
		if (!value) fail(at(key) + ": invalid enum value");
		return *value;
	}

	std::vector<std::string> strings(const std::string& key, std::size_t min_items, std::size_t max_items, std::size_t min, std::size_t max) const {
		const Json& value = need(key);
		if (!value.is_array() || value.size() < min_items || value.size() > max_items) fail(at(key) + ": array size out of range");
		std::vector<std::string> out;
		for (std::size_t i = 0; i < value.size(); ++i) out.push_back(string_of(value[i], at(key) + "[" + std::to_string(i) + "]", min, max));
		return out;
	}

	std::string at(const std::string& key) const { return path_.empty() ? key : path_ + "." + key; }

private:
	static std::string string_of(const Json& value, const std::string& where, std::size_t min, std::size_t max) {
		if (!value.is_string()) fail(where + ": string expected");
		auto text = value.get<std::string>();
		const auto length = lapilli::text::js_length(text);
		if (length < min || length > max) fail(where + ": length out of range");
		return text;
	}

	const Json& object_;
	std::string path_;
};

TaskCapabilities read_capabilities(const Json& value) {
	const Reader r(value, "capabilities");
	r.strict({"runner_kind", "providers", "projects", "contracts", "data_class_max"});
	TaskCapabilities caps;
	caps.runner_kind = r.enumeration<RunnerKind>("runner_kind", parse_runner_kind);
	caps.providers = r.strings("providers", 0, 20, 1, 100);
	caps.projects = r.strings("projects", 0, 200, 1, 100);
	for (const auto& name : r.strings("contracts", 0, 2, 0, 100)) {
		const auto contract = parse_contract(name);
		if (!contract) fail("capabilities.contracts: invalid enum value");
		caps.contracts.push_back(*contract);
	}
	caps.data_class_max = r.enumeration<TaskDataClass>("data_class_max", parse_data_class);
	return caps;
}

TaskApproval read_approval(const Json& value, const std::string& path) {
	const Reader r(value, path);
	r.strict({"card_id", "scope", "answer", "approved_by", "approved_at"});
	TaskApproval a;
	a.card_id = r.string("card_id", 1, 200);
	a.scope = parse_approval_scope(r.string("scope", 1, 100)).value_or(ApprovalScope::Other);
	a.answer = r.string("answer", 1, kApprovalAnswerMax);
	a.approved_by = r.string("approved_by", 1, 200);
	a.approved_at = r.integer("approved_at", 0, static_cast<std::int64_t>(kMaxSafeInteger));
	return a;
}

TaskAssignment read_assignment(const Json& value, const std::string& path) {
	const Reader r(value, path);
	r.strict({"assignment_id", "task_id", "lease_expires_at", "contract", "stage", "project", "provider", "data_class", "untrusted_input", "brief", "approval"});
	TaskAssignment a;
	a.assignment_id = r.string("assignment_id", 1, 100);
	a.task_id = r.string("task_id", 1, 100);
	a.lease_expires_at = r.integer("lease_expires_at", 0, static_cast<std::int64_t>(kMaxSafeInteger));
	a.contract = r.enumeration<TaskContract>("contract", parse_contract);
	a.stage = r.enumeration<TaskStage>("stage", parse_stage);
	a.project = r.string("project", 1, 100);
	a.provider = r.string("provider", 1, 100);
	a.data_class = r.enumeration<TaskDataClass>("data_class", parse_data_class);
	a.untrusted_input = r.boolean("untrusted_input");
	a.brief = r.string("brief", 1, 8000);
	if (const Json* approval = r.find("approval")) a.approval = read_approval(*approval, r.at("approval"));
	return a;
}

Frame read_frame(const std::string& type, const Json& input) {
	const Reader r(input, "");
	if (type == "hello") {
		HelloFrame f;
		f.site_id = r.string("site_id", 0, 1000);
		if (!is_site_id(f.site_id)) fail("site_id: invalid");
		f.token = r.string("token", 1, 512);
		f.site_version = r.optional_string("site_version", 100);
		f.platform = r.optional_string("platform", 100);
		if (f.platform && *f.platform != "win32" && *f.platform != "darwin") fail("platform: invalid enum value");
		return f;
	}
	if (type == "welcome") {
		WelcomeFrame f;
		f.hq_version = r.string("hq_version", 0, 100);
		f.pending_events = r.integer("pending_events", 0, static_cast<std::int64_t>(kMaxSafeInteger));
		return f;
	}
	if (type == "error") {
		ErrorFrame f;
		const auto code = r.string("code", 0, 100);
		bool known = false;
		for (const auto c : {ErrorCode::AuthFailed, ErrorCode::UnsupportedVersion, ErrorCode::InvalidFrame, ErrorCode::Replaced, ErrorCode::Revoked}) {
			if (name_of(c) == code) {
				f.code = c;
				known = true;
			}
		}
		if (!known) fail("code: invalid enum value");
		f.message = r.string("message", 0, 500);
		return f;
	}
	if (type == "task-claim") {
		TaskClaimFrame f;
		f.request_id = r.string("request_id", 1, 100);
		f.capacity = static_cast<int>(r.integer("capacity", 0, 32));
		f.capabilities = read_capabilities(r.need("capabilities"));
		return f;
	}
	if (type == "task-assign") {
		TaskAssignFrame f;
		f.request_id = r.string("request_id", 1, 100);
		const Json& list = r.need("assignments");
		if (!list.is_array() || list.size() > 32) fail("assignments: array size out of range");
		for (std::size_t i = 0; i < list.size(); ++i) f.assignments.push_back(read_assignment(list[i], "assignments[" + std::to_string(i) + "]"));
		return f;
	}
	if (type == "task-heartbeat") {
		TaskHeartbeatFrame f;
		f.assignment_ids = r.strings("assignment_ids", 1, 32, 1, 100);
		return f;
	}
	if (type == "task-lease") {
		TaskLeaseFrame f;
		const Json& list = r.need("leases");
		if (!list.is_array() || list.size() > 32) fail("leases: array size out of range");
		for (std::size_t i = 0; i < list.size(); ++i) {
			const Reader e(list[i], "leases[" + std::to_string(i) + "]");
			e.strict({"assignment_id", "lease_expires_at"});
			TaskLeaseEntry entry;
			entry.assignment_id = e.string("assignment_id", 1, 100);
			if (!e.need("lease_expires_at").is_null()) entry.lease_expires_at = e.integer("lease_expires_at", 0, static_cast<std::int64_t>(kMaxSafeInteger));
			f.leases.push_back(std::move(entry));
		}
		return f;
	}
	if (type == "task-verdict") {
		TaskVerdictFrame f;
		f.assignment_id = r.string("assignment_id", 1, 100);
		f.verdict = r.enumeration<TaskVerdict>("verdict", parse_verdict);
		f.reason = r.string("reason", 0, 2000);
		return f;
	}
	if (type == "task-result") {
		TaskResultFrame f;
		f.assignment_id = r.string("assignment_id", 1, 100);
		f.outcome = r.enumeration<TaskOutcome>("outcome", parse_outcome);
		f.summary = r.string("summary", 0, 4000);
		f.result_url = r.optional_string("result_url", 2000);
		if (f.result_url && !lapilli::url::parse(*f.result_url)) fail("result_url: invalid url");
		if (const Json* usage = r.find("usage")) {
			const Reader u(*usage, "usage");
			u.strict({"input_tokens", "output_tokens"});
			f.usage = TaskUsage{u.integer("input_tokens", 0, static_cast<std::int64_t>(kMaxSafeInteger)),
				u.integer("output_tokens", 0, static_cast<std::int64_t>(kMaxSafeInteger))};
		}
		return f;
	}
	if (type == "task-result-ack") {
		TaskResultAckFrame f;
		f.assignment_id = r.string("assignment_id", 1, 100);
		f.accepted = r.boolean("accepted");
		f.reason = r.optional_string("reason", 100);
		if (f.reason && *f.reason != "duplicate" && *f.reason != "not-holder" && *f.reason != "expired" && *f.reason != "unknown-assignment") {
			fail("reason: invalid enum value");
		}
		return f;
	}
	return RetiredFrame{type};	//usage-report (呼び出し側で種類を確かめてから来る)
}

const std::set<std::string>& known_types() {
	static const std::set<std::string> types{"hello", "welcome", "error", "task-claim", "task-assign", "task-heartbeat", "task-lease",
		"task-verdict", "task-result", "task-result-ack", "usage-report"};
	return types;
}

Json strings_json(const std::vector<std::string>& values) {
	Json out = Json::array();
	for (const auto& v : values) out.push_back(v);
	return out;
}

struct Serializer {
	Json operator()(const HelloFrame& f) const {
		Json j{{"type", "hello"}, {"site_id", f.site_id}, {"token", f.token}};
		if (f.site_version) j["site_version"] = *f.site_version;
		if (f.platform) j["platform"] = *f.platform;
		return j;
	}
	Json operator()(const WelcomeFrame& f) const { return {{"type", "welcome"}, {"hq_version", f.hq_version}, {"pending_events", f.pending_events}}; }
	Json operator()(const ErrorFrame& f) const { return {{"type", "error"}, {"code", std::string(name_of(f.code))}, {"message", f.message}}; }
	Json operator()(const TaskClaimFrame& f) const {
		Json contracts = Json::array();
		for (const auto c : f.capabilities.contracts) contracts.push_back(std::string(name_of(c)));
		return {{"type", "task-claim"}, {"request_id", f.request_id}, {"capacity", f.capacity},
			{"capabilities", {{"runner_kind", std::string(name_of(f.capabilities.runner_kind))}, {"providers", strings_json(f.capabilities.providers)},
				{"projects", strings_json(f.capabilities.projects)}, {"contracts", contracts},
				{"data_class_max", std::string(name_of(f.capabilities.data_class_max))}}}};
	}
	Json operator()(const TaskAssignFrame& f) const {
		Json list = Json::array();
		for (const auto& a : f.assignments) {
			list.push_back({{"assignment_id", a.assignment_id}, {"task_id", a.task_id}, {"lease_expires_at", a.lease_expires_at},
				{"contract", std::string(name_of(a.contract))}, {"stage", std::string(name_of(a.stage))}, {"project", a.project},
				{"provider", a.provider}, {"data_class", std::string(name_of(a.data_class))}, {"untrusted_input", a.untrusted_input},
				{"brief", a.brief}});
			if (!a.approval) continue;
			list.back()["approval"] = {{"card_id", a.approval->card_id}, {"scope", std::string(name_of(a.approval->scope))}, {"answer", a.approval->answer},
				{"approved_by", a.approval->approved_by}, {"approved_at", a.approval->approved_at}};
		}
		return {{"type", "task-assign"}, {"request_id", f.request_id}, {"assignments", list}};
	}
	Json operator()(const TaskHeartbeatFrame& f) const { return {{"type", "task-heartbeat"}, {"assignment_ids", strings_json(f.assignment_ids)}}; }
	Json operator()(const TaskLeaseFrame& f) const {
		Json list = Json::array();
		for (const auto& l : f.leases) {
			Json entry{{"assignment_id", l.assignment_id}};
			entry["lease_expires_at"] = l.lease_expires_at ? Json(*l.lease_expires_at) : Json(nullptr);
			list.push_back(entry);
		}
		return {{"type", "task-lease"}, {"leases", list}};
	}
	Json operator()(const TaskVerdictFrame& f) const {
		return {{"type", "task-verdict"}, {"assignment_id", f.assignment_id}, {"verdict", std::string(name_of(f.verdict))}, {"reason", f.reason}};
	}
	Json operator()(const TaskResultFrame& f) const {
		Json j{{"type", "task-result"}, {"assignment_id", f.assignment_id}, {"outcome", std::string(name_of(f.outcome))}, {"summary", f.summary}};
		if (f.result_url) j["result_url"] = *f.result_url;
		if (f.usage) j["usage"] = {{"input_tokens", f.usage->input_tokens}, {"output_tokens", f.usage->output_tokens}};
		return j;
	}
	Json operator()(const TaskResultAckFrame& f) const {
		Json j{{"type", "task-result-ack"}, {"assignment_id", f.assignment_id}, {"accepted", f.accepted}};
		if (f.reason) j["reason"] = *f.reason;
		return j;
	}
	Json operator()(const RetiredFrame& f) const { return {{"type", f.type}}; }
};

} // namespace

std::string_view name_of(ErrorCode code) {
	switch (code) {
	case ErrorCode::AuthFailed: return "auth_failed";
	case ErrorCode::UnsupportedVersion: return "unsupported_version";
	case ErrorCode::InvalidFrame: return "invalid_frame";
	case ErrorCode::Replaced: return "replaced";
	case ErrorCode::Revoked: return "revoked";
	}
	return "";
}

std::string_view name_of(ParseFailure reason) {
	switch (reason) {
	case ParseFailure::InvalidFrame: return "invalid_frame";
	case ParseFailure::UnsupportedVersion: return "unsupported_version";
	case ParseFailure::UnknownType: return "unknown_type";
	}
	return "";
}

bool is_site_id(std::string_view text) {
	if (text.size() < 2 || text.size() > 64) return false;
	for (std::size_t i = 0; i < text.size(); ++i) {
		const char c = text[i];
		const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
		if (!alnum && (i == 0 || c != '-')) return false;
	}
	return true;
}

ParseResult parse_frame(std::string_view text) {
	ParseResult result;
	const auto input = lapilli::json::try_parse(text);
	if (!input) {
		result.detail = "not JSON";
		return result;
	}
	if (!input->is_object() || !input->contains("type") || !(*input)["type"].is_string()) {
		result.detail = "missing string type";
		return result;
	}
	const auto version = input->contains("v") ? as_integer((*input)["v"]) : std::nullopt;
	if (version != kProtocolVersion) {
		result.reason = ParseFailure::UnsupportedVersion;
		result.detail = clamp_detail("v=" + (input->contains("v") ? lapilli::json::stringify((*input)["v"]) : std::string("undefined")));
		return result;
	}
	const auto type = (*input)["type"].get<std::string>();
	if (!known_types().count(type)) {
		result.reason = ParseFailure::UnknownType;
		result.detail = clamp_detail(type);
		return result;
	}
	try {
		result.frame = read_frame(type, *input);
	} catch (const FrameError& error) {
		result.reason = ParseFailure::InvalidFrame;
		result.detail = clamp_detail(error.what());
	}
	return result;
}

std::string serialize_frame(const Frame& frame) {
	Json body = std::visit(Serializer{}, frame);
	Json out = Json::object();
	out["v"] = kProtocolVersion;
	for (auto& item : body.items()) out[item.key()] = item.value();
	return lapilli::json::stringify(out);
}

std::string_view frame_type(const Frame& frame) {
	return std::visit([](const auto& f) -> std::string_view {
		using T = std::decay_t<decltype(f)>;
		if constexpr (std::is_same_v<T, HelloFrame>) return "hello";
		else if constexpr (std::is_same_v<T, WelcomeFrame>) return "welcome";
		else if constexpr (std::is_same_v<T, ErrorFrame>) return "error";
		else if constexpr (std::is_same_v<T, TaskClaimFrame>) return "task-claim";
		else if constexpr (std::is_same_v<T, TaskAssignFrame>) return "task-assign";
		else if constexpr (std::is_same_v<T, TaskHeartbeatFrame>) return "task-heartbeat";
		else if constexpr (std::is_same_v<T, TaskLeaseFrame>) return "task-lease";
		else if constexpr (std::is_same_v<T, TaskVerdictFrame>) return "task-verdict";
		else if constexpr (std::is_same_v<T, TaskResultFrame>) return "task-result";
		else if constexpr (std::is_same_v<T, TaskResultAckFrame>) return "task-result-ack";
		else return "usage-report";
	}, frame);
}

} // namespace concordia::federation
