// Domain: chat-platforms
#include "teams/cards.hpp"

#include "teams/surfaces.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::teams {

namespace {

constexpr long long kMaxBody = 3800;

Json message_with(Json embed) { return Json{{"embeds", Json::array({std::move(embed)})}, {"allowed_mentions", Json{{"parse", Json::array()}}}}; }

std::string joined(const std::vector<std::string>& parts, const char* separator) {
	std::string out;
	for (const auto& part : parts) out += (out.empty() ? "" : separator) + part;
	return out;
}

std::string truncated(const std::string& body) {
	const auto length = static_cast<long long>(lapilli::text::js_length(body));
	if (length <= kMaxBody) return body;
	return lapilli::text::js_slice(body, 0, kMaxBody) + "\n…(以下省略: " + std::to_string(length - kMaxBody) + " 文字)";
}

} // namespace

AuditCard created_card(const std::string& event_id, const Json& team) {
	return {"created:" + event_id, team.at("id").get<std::string>(),
		Json{{"title", "Team created"}, {"description", "`" + team.at("name").get<std::string>() + "` (" + team.at("slug").get<std::string>() + ")"}, {"color", 0x57f287}}};
}

AuditCard changed_card(const std::string& event_id, const std::string& team_id, const std::vector<std::string>& fields) {
	return {"changed:" + event_id, team_id, Json{{"title", "Team settings changed"}, {"description", "Fields: " + joined(fields, ", ")}, {"color", 0xfee75c}}};
}

AuditCard role_card(const RoleChangeNotice& notice) {
	std::vector<std::pair<std::string, int>> counts;	//出てきた順
	for (const auto& result : notice.results) {
		const auto it = std::find_if(counts.begin(), counts.end(), [&](const auto& c) { return c.first == result.status; });
		if (it == counts.end()) counts.emplace_back(result.status, 1);
		else ++it->second;
	}
	std::vector<std::string> parts;
	for (const auto& [status, count] : counts) parts.push_back(status + " " + std::to_string(count) + "件");
	return {"role-assignment:" + notice.audit_id, notice.team_id,
		Json{{"title", notice.add ? "チームロール付与" : "チームロール解除"}, {"description", "ロール ID `" + notice.role_id + "`\n" + joined(parts, " / ")},
			{"footer", Json{{"text", "監査 ID " + notice.audit_id}}}}};
}

void post_audit_card(org::Store& store, const org::Clock& clock, const Guild& guild, const AuditCard& card, const Log& log) {
	//面が無いうちに登録すると、後で面ができても出せないので先に確かめる
	const auto channel_id = surface_channel(store, card.team_id, kNoticeSurface);
	if (!channel_id) return log("team-audit-card: AI通知 surface missing for team=" + card.team_id + ", skip");
	const auto claimed = store.write([&](org::Tx& tx) {
		return tx.exec("INSERT INTO team_audit_posts(dedupe_key, team_id, posted_at) VALUES (?, ?, ?) ON CONFLICT(dedupe_key) DO NOTHING",
			{card.dedupe_key, card.team_id, clock.now_ms()});
	});
	if (claimed != 1) return log("team-audit-card: skip duplicate " + card.dedupe_key);
	const auto channel = guild.channel(*channel_id);
	if (!channel || !channel->is(ChannelType::text)) return log("team-audit-card: AI通知 channel is not usable for team=" + card.team_id);
	guild.send(*channel_id, message_with(card.embed));
}

Json report_message(const ReportCard& card) {
	const auto* kind = find_card_kind(card.kind);
	if (!kind) throw std::invalid_argument("unknown team card kind");
	Json embed{{"title", card.title}, {"description", truncated(card.body)}, {"color", kind->color}};
	if (!kind->author.empty()) embed["author"] = Json{{"name", std::string(kind->author)}};
	return message_with(std::move(embed));
}

bool post_report_card(org::Store& store, const Guild& guild, const ReportCard& card, const Log& log) {
	const auto message = report_message(card);
	const auto channel_id = surface_channel(store, card.team_id, find_card_kind(card.kind)->surface);
	if (!channel_id) {
		log("team-post-card: surface missing for team=" + card.team_id + " kind=" + card.kind + ", skip");
		return false;
	}
	const auto channel = guild.channel(*channel_id);
	if (!channel || !channel->is(ChannelType::text)) {
		log("team-post-card: channel is not usable for team=" + card.team_id);
		return false;
	}
	guild.send(*channel_id, message);
	return true;
}

} // namespace concordia::teams
