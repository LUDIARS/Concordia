// Domain: custom-frontend
// @spec カスタマイズドフロントエンド / 5. API と通信
#include "custom_frontend/contract.hpp"

#include <algorithm>
#include <array>

namespace concordia::custom_frontend {

namespace {

//答えるのに、外のサービス (Revisor・Actio・Excubitor など) へ聞かない物
constexpr std::array<std::string_view, 16> kLocal = {"cards.list", "work.list", "work.repos", "sessions.list", "sessions.conflicts", "machines.list", "tasks.list", "tasks.get", "desk.list",
	"desk.get", "loops.list", "loops.show", "session-runs.status", "auto-loop.status", "auto-loop.mine", "events.list"};

constexpr std::string_view kGathered = "events.list";	//ほかの口の中身をまとめた物

FrontOperation workflow(const char* verb, WorkflowVerb which, bool writes, std::int64_t fresh_ms, std::vector<interfaces::Field> fields = {}) {
	return {.name = std::string("workflows.") + verb, .writes = writes, .fresh_ms = fresh_ms, .listed = nullptr, .workflow = which, .fields = std::move(fields)};
}

std::vector<FrontOperation> build() {
	std::vector<FrontOperation> out;
	for (const auto& operation : interfaces::catalog()) {
		if (!interfaces::offered_to_assistant(operation)) continue;
		const bool local = std::ranges::find(kLocal, operation.name()) != kLocal.end();
		out.push_back({.name = operation.name(), .writes = operation.level == interfaces::Level::Write, .fresh_ms = local ? kLocalFreshMs : kRemoteFreshMs, .listed = &operation, .workflow = std::nullopt, .fields = operation.fields(),
			.by_grants = operation.name() == kGathered});
	}
	const auto definition = [] { return interfaces::described(interfaces::json_value("draft"), "{project, uid?, baseRev?, group, title, definition}。形は /v1/ana/workflows と同じ"); };
	out.push_back(workflow("list", WorkflowVerb::list, false, kLocalFreshMs));
	out.push_back(workflow("parts", WorkflowVerb::parts, false, kRemoteFreshMs, {interfaces::text("project", 1, 100)}));
	out.push_back(workflow("show", WorkflowVerb::show, false, kLocalFreshMs, {interfaces::text("uid", 1, 100)}));
	out.push_back(workflow("drafts", WorkflowVerb::drafts, false, 0));
	out.push_back(workflow("check", WorkflowVerb::check, true, 0, {definition()}));	//何も残さないが、要るのは編集する人だけなので「書く」許可に入れる
	out.push_back(workflow("draft", WorkflowVerb::draft, true, 0, {definition()}));
	return out;
}

} // namespace

Answer refused(int status, std::string_view error, std::string_view message) {
	Json body{{"error", std::string(error)}};
	if (!message.empty()) body["message"] = std::string(message);
	return {status, std::move(body)};
}

std::string FrontOperation::grant() const { return name.substr(0, name.find('.')) + (writes ? ":write" : ":read"); }

const std::vector<FrontOperation>& front_operations() {
	static const std::vector<FrontOperation> kAll = build();
	return kAll;
}

const FrontOperation* find_front_operation(std::string_view name) {
	const auto found = std::ranges::find(front_operations(), name, &FrontOperation::name);
	return found == front_operations().end() ? nullptr : &*found;
}

std::vector<std::string> front_grants() {
	std::vector<std::string> out;
	for (const auto& operation : front_operations()) {
		auto grant = operation.grant();
		if (std::ranges::find(out, grant) == out.end()) out.push_back(std::move(grant));
	}
	return out;
}

bool is_front_grant(std::string_view text) {
	static const auto kGrants = front_grants();
	return std::ranges::find(kGrants, text) != kGrants.end();
}

bool allows(const std::vector<std::string>& grants, const FrontOperation& operation) { return std::ranges::find(grants, operation.grant()) != grants.end(); }

} // namespace concordia::custom_frontend
