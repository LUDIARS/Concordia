// Domain: session-runs
#include "session_runs/calls.hpp"

namespace concordia::session_runs {

std::string_view name_of(LauncherCall value) {
	switch (value) {
	case LauncherCall::Reserved: return "reserved";
	case LauncherCall::Launch: return "launch";
	case LauncherCall::Receipt: return "receipt";
	}
	return "reserved";
}
std::string_view name_of(AttemptCall value) {
	switch (value) {
	case AttemptCall::Claim: return "claim";
	case AttemptCall::Report: return "report";
	case AttemptCall::Finish: return "finish";
	}
	return "claim";
}
std::optional<LauncherCall> parse_launcher_call(std::string_view text) {
	for (const auto each : {LauncherCall::Reserved, LauncherCall::Launch, LauncherCall::Receipt}) {
		if (name_of(each) == text) return each;
	}
	return std::nullopt;
}
std::optional<AttemptCall> parse_attempt_call(std::string_view text) {
	for (const auto each : {AttemptCall::Claim, AttemptCall::Report, AttemptCall::Finish}) {
		if (name_of(each) == text) return each;
	}
	return std::nullopt;
}

} // namespace concordia::session_runs
