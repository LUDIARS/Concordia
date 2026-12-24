// Domain: chat-platforms
#include "teams/roles.hpp"

#include "org/registry.hpp"
#include "shared/unicode.hpp"

#include <algorithm>
#include <set>

namespace concordia::teams {

namespace {

//JS の \p{White_Space}・\p{Dash_Punctuation} と、TS 版が挙げた字
bool is_tag_noise(char32_t c) {
	static constexpr char32_t kOther[] = {0x20, 0x85, 0xA0, 0x1680, 0x2028, 0x2029, 0x202F, 0x205F, 0x3000, U'-', 0x58A, 0x5BE, 0x1400, 0x1806, 0x2E17, 0x2E1A, 0x2E3A,
		0x2E3B, 0x2E40, 0x2E5D, 0x301C, 0x3030, 0x30A0, 0xFE31, 0xFE32, 0xFE58, 0xFE63, 0xFF0D, 0x10D6E, 0x10EAD, U'_', 0x30FB, 0xB7, 0xFEFF};
	return (c >= 0x09 && c <= 0x0D) || (c >= 0x2000 && c <= 0x200A) || (c >= 0x2010 && c <= 0x2015) || std::find(std::begin(kOther), std::end(kOther), c) != std::end(kOther);
}

std::string normalize_tag(const std::string& text) {
	std::u32string kept;
	for (const char32_t c : shared::to_code_points(shared::unicode_lower(shared::nfkc(text)))) {
		if (!is_tag_noise(c)) kept += c;
	}
	return shared::from_code_points(kept);
}

std::string failure_of(const DiscordError& error) {
	if (error.unknown_member()) return "not_member";
	return error.status == 403 ? "discord_denied" : "discord_unavailable";
}

MemberResult failed(const std::string& user_id, const std::string& reason) {
	if (reason == "not_member") return {user_id, reason, std::nullopt};
	return {user_id, "failed", reason};
}

Json result_json(const MemberResult& result) {
	Json out{{"discord_user_id", result.user_id}, {"status", result.status}};
	if (result.reason) out["reason"] = *result.reason;
	return out;
}

std::string start_audit(org::Store& store, const org::Clock& clock, const std::string& team_id, const std::string& guild_id, const RoleActor& actor, const std::string& role_id,
	const RoleRequest& request, const std::string& error) {
	return store.write([&](org::Tx& tx) {
		const auto id = clock.new_uuid();
		const auto problem = error.empty() ? Json(nullptr) : Json(error);
		tx.exec("INSERT INTO team_role_assignment_audits(id, team_id, guild_id, actor, role_id, action, dry_run, error, created_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
			{id, team_id, guild_id, actor.audit_name, role_id.empty() ? Json(nullptr) : Json(role_id), request.add ? "add" : "remove", request.dry_run ? 1 : 0, problem, clock.now_ms()});
		for (const auto& user_id : request.user_ids) {
			tx.exec("INSERT INTO team_role_assignment_outcomes(audit_id, discord_user_id, status, reason) VALUES (?, ?, ?, ?)",
				{id, user_id, error.empty() ? "pending" : "rejected", problem});
		}
		return id;
	});
}

void record_result(org::Store& store, const std::string& audit_id, const MemberResult& result) {
	store.write([&](org::Tx& tx) {
		return tx.exec("UPDATE team_role_assignment_outcomes SET status = ?, reason = ? WHERE audit_id = ? AND discord_user_id = ?",
			{result.status, org::or_null(result.reason), audit_id, result.user_id});
	});
}

//依頼した人が今その役職を管理できるか。確かめられなければ「できない」
bool actor_can_manage(const Guild& guild, const GuildInfo& info, const std::string& user_id, const Role& role) {
	try {
		const auto member = guild.member(user_id);
		if ((info.permissions_of(user_id, member.roles) & permission::manage_roles) == 0) return false;
		const auto* top = info.highest(member.roles);
		return user_id == info.owner_id || (top && is_above(*top, role));
	} catch (const std::exception&) {
		return false;
	}
}

bool bot_can_manage(const Guild& guild, const GuildInfo& info, const Role& role) {
	if (role.managed) return false;
	const auto bot = guild.member(guild.bot_user_id());
	const auto* top = info.highest(bot.roles);
	return (info.permissions_of(bot.user_id, bot.roles) & permission::manage_roles) != 0 && top && is_above(*top, role);
}

} // namespace

bool is_safe_role(const Role& role) { return !role.managed && role.permissions == 0 && !role.mentionable && !role.hoist; }

RoleChoice choose_role(const std::string& name, const std::vector<std::string>& allowed, const std::vector<Role>& roles) {
	if (std::find(allowed.begin(), allowed.end(), name) == allowed.end()) return {{}, "role_not_configured"};
	const Role* found = nullptr;
	for (const auto& role : roles) {
		if (role.name != name) continue;
		if (found) return {{}, "role_name_ambiguous"};
		found = &role;
	}
	if (!found) return {{}, "role_not_found"};
	if (!is_safe_role(*found)) return {{}, "unsafe_role"};
	return {found->id, {}};
}

TagMatch match_member_tag(const Member& member, const MemberTags& tags, const std::string& role_name) {
	const auto shown = normalize_tag(member.nickname ? *member.nickname : member.global_name ? *member.global_name : member.username);
	std::size_t matches = 0;
	bool wanted = false;
	for (const auto& [role, markers] : tags) {
		const bool hit = std::any_of(markers.begin(), markers.end(), [&](const std::string& marker) {
			const auto normalized = normalize_tag(marker);
			return !normalized.empty() && shown.find(normalized) != std::string::npos;
		});
		if (!hit) continue;
		++matches;
		wanted = wanted || role == role_name;
	}
	if (!wanted) return TagMatch::unmatched;
	return matches == 1 ? TagMatch::matched : TagMatch::ambiguous;
}

TeamRoleSettings role_settings(const Json& team) {
	const auto settings = lapilli::json::parse(team.at("settings_json").get<std::string>());
	return {org::text_of(team, "subsidiary_id"), settings.value("discord_role_names", std::vector<std::string>{}), settings.value("discord_member_tags", MemberTags{})};
}

Json role_outcome_json(const RoleOutcome& outcome) {
	if (!outcome.error.empty()) return Json{{"error", outcome.error}};
	Json results = Json::array();
	for (const auto& result : outcome.results) results.push_back(result_json(result));
	return Json{{"role_id", outcome.role_id}, {"dry_run", outcome.dry_run}, {"results", std::move(results)}};
}

std::optional<TeamRoleSettings> RoleAssigner::settings_of(const std::string& team_id) {
	const auto team = org::find_team(*deps_.store, team_id, false);
	return team ? std::optional(role_settings(*team)) : std::nullopt;
}

std::shared_ptr<std::mutex> RoleAssigner::lock_for(const std::string& guild_id) {
	const std::lock_guard lock(locks_mutex_);
	auto& entry = locks_[guild_id];
	if (!entry) entry = std::make_shared<std::mutex>();
	return entry;
}

MemberResult RoleAssigner::change_member(const Guild& guild, const std::string& user_id, const Role& role, const RoleRequest& request, const std::string& audit_id,
	const std::function<bool()>& still_configured) {
	try {
		const auto member = guild.member(user_id);
		const bool has = std::find(member.roles.begin(), member.roles.end(), role.id) != member.roles.end();
		const bool change = has != request.add;
		const std::string status = request.add ? (change ? "added" : "already_has") : (change ? "removed" : "not_has");
		if (!change || request.dry_run) return {user_id, status, std::nullopt};
		if (!still_configured()) return failed(user_id, "role_changed");
		const auto info = guild.info();
		if (choose_role(role.name, {role.name}, info.roles).role_id != role.id) return failed(user_id, "role_changed");
		if (!bot_can_manage(guild, info, role)) return failed(user_id, "bot_cannot_manage_role");
		guild.change_member_role(user_id, role.id, request.add, "Cc team role assignment " + audit_id);
		return {user_id, status, std::nullopt};
	} catch (const DiscordError& error) {
		return failed(user_id, failure_of(error));
	}
}

RoleOutcome RoleAssigner::assign_guarded(const std::string& team_id, const RoleActor& actor, const RoleRequest& given, const StillSame& still_same) {
	const auto refuse = [](const std::string& error) { return RoleOutcome{error, {}, false, {}}; };
	const auto team = settings_of(team_id);
	if (!team) return refuse("team_not_found");
	const auto guild = deps_.guild_for(team->subsidiary_id);
	if (!guild) return refuse("discord_unavailable");
	if (actor.discord_user_id && actor.discord_guild_id != guild->id()) return refuse("team_not_found");

	auto request = given;
	request.user_ids.clear();
	for (const auto& id : given.user_ids) {
		if (std::find(request.user_ids.begin(), request.user_ids.end(), id) == request.user_ids.end()) request.user_ids.push_back(id);
	}
	const auto turn = lock_for(guild->id());
	const std::lock_guard lock(*turn);
	const auto current = settings_of(team_id);
	if (!current || current->subsidiary_id != team->subsidiary_id) return refuse("team_not_found");
	if (still_same && !still_same(*current)) return refuse("role_changed");

	const auto reject = [&](const std::string& error) {
		start_audit(*deps_.store, deps_.clock, team_id, guild->id(), actor, {}, request, error);
		return refuse(error);
	};
	const auto& names = current->role_names;
	if (std::find(names.begin(), names.end(), request.role_name) == names.end()) return reject("role_not_configured");
	GuildInfo info;
	try {
		info = guild->info();
	} catch (const DiscordError& error) {
		return reject(error.status == 403 ? "discord_denied" : "discord_unavailable");
	}
	const auto chosen = choose_role(request.role_name, names, info.roles);
	if (!chosen.error.empty()) return reject(chosen.error);
	const auto role = *info.role(chosen.role_id);
	const auto audit = [&](const std::string& error) { return start_audit(*deps_.store, deps_.clock, team_id, guild->id(), actor, role.id, request, error); };
	if (actor.discord_user_id && !actor_can_manage(*guild, info, *actor.discord_user_id, role)) {
		audit("actor_cannot_manage_role");
		return refuse("actor_cannot_manage_role");
	}

	const auto audit_id = audit({});
	RoleOutcome outcome{{}, role.id, request.dry_run, {}};
	const auto still_configured = [&] {
		const auto latest = settings_of(team_id);
		return latest && latest->subsidiary_id == team->subsidiary_id &&
			std::find(latest->role_names.begin(), latest->role_names.end(), request.role_name) != latest->role_names.end() && (!still_same || still_same(*latest));
	};
	for (const auto& user_id : request.user_ids) {
		outcome.results.push_back(change_member(*guild, user_id, role, request, audit_id, still_configured));
		record_result(*deps_.store, audit_id, outcome.results.back());
	}
	if (!request.dry_run && !outcome.results.empty() && deps_.publish) deps_.publish({audit_id, team_id, role.id, request.add, outcome.results});
	return outcome;
}

RoleOutcome RoleAssigner::assign(const std::string& team_id, const RoleActor& actor, const RoleRequest& request) { return assign_guarded(team_id, actor, request, {}); }

Json RoleAssigner::assign_by_tag(const std::string& team_id, const RoleActor& actor, const std::string& role_name, bool dry_run) {
	const auto team = settings_of(team_id);
	if (!team) return Json{{"error", "team_not_found"}};
	if (std::find(team->role_names.begin(), team->role_names.end(), role_name) == team->role_names.end()) return Json{{"error", "role_not_configured"}};
	const auto unavailable = [](const char* reason) { return Json{{"error", "members_unavailable"}, {"reason", reason}}; };
	const auto guild = deps_.guild_for(team->subsidiary_id);
	if (!guild) return unavailable("guild_unavailable");
	std::vector<Member> members;
	try {
		members = guild->members();
	} catch (const DiscordError& error) {
		return unavailable(error.status == 401 || error.status == 403 ? "permission_or_intent" : "discord_request_failed");
	} catch (const std::exception&) {
		return unavailable("discord_request_failed");
	}
	RoleRequest request{role_name, true, {}, dry_run};
	std::vector<std::string> ambiguous;
	for (const auto& member : members) {
		const auto match = match_member_tag(member, team->member_tags, role_name);
		if (match == TagMatch::matched) request.user_ids.push_back(member.user_id);
		if (match == TagMatch::ambiguous) ambiguous.push_back(member.user_id);
	}
	const auto outcome = assign_guarded(team_id, actor, request,
		[&team](const TeamRoleSettings& now) { return now.subsidiary_id == team->subsidiary_id && now.member_tags == team->member_tags; });
	if (!outcome.error.empty()) return Json{{"error", outcome.error}};
	Json counts{{"matched", outcome.results.size()}, {"added", 0}, {"already_has", 0}, {"ambiguous", ambiguous.size()}, {"failed", 0}};
	Json results = Json::array();
	const auto add = [&results](const std::string& id, const std::string& status) { results.push_back(Json{{"discord_user_id", id}, {"status", status}}); };
	for (const auto& result : outcome.results) {
		const auto status = result.status == "added" || result.status == "already_has" ? result.status : "failed";
		counts[status] = counts.at(status).get<int>() + 1;
		add(result.user_id, status);
	}
	for (const auto& id : ambiguous) add(id, "ambiguous");
	return Json{{"dry_run", outcome.dry_run}, {"counts", std::move(counts)}, {"results", std::move(results)}};
}

} // namespace concordia::teams
