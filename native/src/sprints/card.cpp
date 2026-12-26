// Domain: sprint-dialogues
#include "sprints/card.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <map>
#include <vector>

namespace concordia::sprints {

namespace {

constexpr int kPrimary = 1;
constexpr int kSecondary = 2;
constexpr int kDanger = 4;
constexpr int kLink = 5;

std::string part(const Json& projection, const char* key, long long max) { return lapilli::text::js_slice(projection.at(key).get<std::string>(), 0, max); }

std::string phase_text(const Json& projection) {
	static const std::map<std::string, std::string> kPhases = {{"planning", "計画"}, {"implementation", "実装"}, {"acceptance", "受入確認"}, {"retrospective", "振り返り"},
		{"next_planning", "次スプリント計画"}};
	return (projection.at("closed") == true ? std::string("完了・次スプリント開始済み") : kPhases.at(projection.at("phase").get<std::string>())) +
		(projection.at("held") == true ? "（保留中）" : "");
}

std::string paragraphs(const std::vector<std::string>& parts, bool keep_empty) {
	std::string out;
	bool first = true;
	for (const auto& text : parts) {
		if (text.empty() && !keep_empty) continue;
		out += (first ? "" : "\n\n") + text;
		first = false;
	}
	return out;
}

std::vector<std::string> choices_for(const Json& p) {
	if (p.at("closed") == true) return {};
	if (p.at("held") == true) return {"resume", "reject"};
	return {p.at("phase") == "implementation" ? "resubmit" : "approve", "reject", "hold"};
}

} // namespace

std::string_view choice_label(std::string_view action) {
	if (action == "approve") return "承認・確定";
	if (action == "reject") return "差し戻す";
	if (action == "hold") return "保留する";
	if (action == "resume") return "保留を解除";
	if (action == "resubmit") return "修正を再提出";
	return {};
}

std::string planning_url(const Json& projection, const std::string& origin) {
	const auto base = lapilli::url::parse(origin);
	const auto url = base ? base->resolve(projection.at("actioPath").get<std::string>()) : std::nullopt;
	if (!url) throw std::runtime_error("Actio の公開 URL が不正です。");
	return url->href();
}

Json sprint_card(const Dialogue& dialogue, const std::string& origin) {
	const auto& p = dialogue.projection;
	Json row = Json::array();
	for (const auto& action : choices_for(p)) {
		row.push_back(Json{{"type", 2}, {"custom_id", "sd:" + dialogue.id + ":" + std::to_string(dialogue.revision()) + ":" + action}, {"label", std::string(choice_label(action))},
			{"style", action == "reject" ? kDanger : action == "approve" || action == "resubmit" ? kPrimary : kSecondary}});
	}
	row.push_back(Json{{"type", 2}, {"label", "Actioで内容を確認"}, {"style", kLink}, {"url", planning_url(p, origin)}});
	const auto closing = p.at("closed") == true ? "このスプリントの判断は完了しました。履歴はこのスレッドに残ります。"
												: "決定はボタンから理由と対象を入力してください。Actioで本人とチーム権限を確認してから反映します。";
	const auto content = paragraphs({"**" + part(p, "sprintName", 150) + " — " + phase_text(p) + "**",
										"版 " + std::to_string(dialogue.revision()) + " / 確認対象 " + part(p, "sourceFingerprint", 40), part(p, "reason", 200), part(p, "summary", 1000), closing,
										"sprint-dialogue:" + dialogue.id}, false);
	return Json{{"content", content}, {"components", Json::array({Json{{"type", 1}, {"components", std::move(row)}}})}, {"allowed_mentions", Json{{"parse", Json::array()}}}};
}

std::string phase_notice_text(const Json& p, const std::string& origin) {
	return paragraphs({"**" + part(p, "sprintName", 150) + ": " + phase_text(p) + "** / 版 " + std::to_string(p.at("revision").get<std::int64_t>()), part(p, "reason", 700),
						  p.at("closed") == true ? "このスプリントの確認は完了しました。" : "現在の確認カードから判断してください。", planning_url(p, origin)}, true);
}

std::string result_text(const EventRecord& record) {
	const auto& ack = record.acknowledgement.value();
	return std::string("**") + (ack.at("outcome") == "applied" ? "回答を反映しました" : "回答を反映できませんでした") + " / 版 " +
		std::to_string(record.event.at("revision").get<std::int64_t>()) + "**\n" + ack.at("reason").get<std::string>();
}

} // namespace concordia::sprints
