// Domain: service-chain
#include "chain/execute.hpp"

#include <array>
#include <cstdio>
#include <utility>

namespace concordia::chain {

using lapilli::Json;

namespace {

constexpr std::array<std::pair<std::uint16_t, const char*>, 12> kReasons{{
	{0x0001, "Excubitor が要求の形を読めませんでした"},
	{0x0002, "Excubitor がこの操作をまだ受けません (版が古い)"},
	{0x0301, "Excubitor がこの契約の版に対応していません"},
	{kUnauthenticated, "Excubitor が Concordia の資格を認めませんでした"},
	{0x0303, "Excubitor が要求の内容を受け付けませんでした"},
	{kForbidden, "Excubitor がこの操作を Concordia に許していません"},
	{kPinMismatch, "Excubitor の宣言が変わりました"},
	{0x0308, "Excubitor が受け付ける期限を過ぎました"},
	{0x0309, "同じ仕事が、違う内容でもう受け付けられています"},
	{0x030f, "このサービスは Excubitor に登録されていないか、無効です"},
	{kBusy, "同じサービスのほかの操作か、毎日の更新が動いています"},
	{kUnavailable, "Excubitor の監督役につながりません"},
}};

} // namespace

Json to_json(const ExecuteOrder& v) {
	Json out{{"ctx", {{"tenant", v.tenant}, {"project", v.project}, {"chain", v.chain}, {"call", v.call}, {"unitLimit", kUnitLimit}}},
		{"target", ana::to_json(v.target)},
		{"origin", {{"by", v.start.by}, {"root", v.start.run}, {"run", v.start.run}, {"step", v.step}, {"entry", v.start.entry}}}, {"idem", v.idem},
		{"inputHash", v.input_hash}, {"args", v.args}, {"acceptBy", ana::format_time(v.accept_by)}, {"deadline", ana::format_time(v.deadline)},
		{"waitMs", v.wait_ms}};
	if (v.previous_kick) out["previousKick"] = *v.previous_kick;
	return out;
}

Json describe_params(const std::string& tenant, const std::string& project, const std::string& chain, const std::string& service) {
	return Json{{"ctx", {{"tenant", tenant}, {"project", project}, {"chain", chain}, {"call", "1"}, {"unitLimit", 1}}}, {"service", service}};
}

std::optional<Start> start_of(const std::string& kind, const std::string& run) {
	for (const char* known : {excubitor::kConfirmStartWork, excubitor::kConfirmOkWork, excubitor::kConfirmNgWork}) {
		if (kind == known) return Start{"person", "confirm", run};
	}
	if (kind == excubitor::kExRunWork || kind == excubitor::kExRebootWork) return Start{"person", kind, run};
	if (kind == excubitor::kCheckoutDeployWork) return Start{"service", kind, run};
	return std::nullopt;
}

const char* subject_of(excubitor::ServiceAction action) {
	switch (action) {
	case excubitor::ServiceAction::start: return "service.start";
	case excubitor::ServiceAction::stop: return "service.stop";
	case excubitor::ServiceAction::restart: return "service.restart";
	}
	return "service.start";
}

std::string refusal_text(const celeritas::Refused& refused) {
	for (const auto& [code, text] : kReasons) {
		if (code == refused.code) return text;
	}
	std::array<char, 16> number{};
	std::snprintf(number.data(), number.size(), "0x%04x", static_cast<unsigned>(refused.code));
	return "Excubitor が断りました (" + std::string(number.data()) + ")";
}

} // namespace concordia::chain
