// Domain: governance
// P5b: 社員名簿・持ち主の判定・管理トークンで守る /v1/staff (TS 版 src/staff/*.test.ts・api/staff.test.ts の場合を写す)
#include "config/env.hpp"
#include "http/access.hpp"
#include "http/staff_routes.hpp"
#include "staff/authorization.hpp"
#include "staff/owner_principal.hpp"
#include "staff/repository.hpp"
#include "staff/roles.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <algorithm>

using namespace concordia;
using namespace concordia::staff;
using lapilli::json::Json;
using lapilli::http::ServerRequest;
using lapilli::sqlite::Database;

namespace {

const std::string kOwner = "100000000000000001";
const std::string kTrusted = "100000000000000002";
const std::string kOther = "100000000000000003";
const std::string kSlackOwner = "UOWNER001";
const std::string kSlackTrusted = "UTRUST001";

Database memory_db() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	auto db = Database::open(":memory:", options);
	ensure_staff_schema(db);
	return db;
}

OwnerPrincipal sample_principal() {
	OwnerPrincipalSource source;
	source.owner_discord_ids = " " + kOwner + " ";
	source.trusted_discord_ids = kTrusted + "; " + kOwner;
	source.owner_slack_ids = kSlackOwner;
	source.trusted_slack_ids = kSlackTrusted + ",";
	return parse_owner_principal(source);
}

ServerRequest request(std::string method, std::string target, std::string body = {}) {
	ServerRequest r;
	r.method = std::move(method);
	r.target = target;
	const auto q = target.find('?');
	r.path = target.substr(0, q);
	if (q != std::string::npos) r.query = target.substr(q + 1);
	r.body = std::move(body);
	r.remote_address = "127.0.0.1";
	return r;
}

http::RequestContext admin_context(web_sso::AdminActor actor = web_sso::AdminActor::Allowed) {
	http::RequestContext context;
	context.admin_actor = actor;
	return context;
}

Json body_of(const lapilli::http::ServerResponse& response) {
	return lapilli::json::parse(response.body);
}

} // namespace

LAPILLI_TEST("役職: 上位は下位を含み、未登録は staff 相当。操作の最低役職は TS 版の表と同じ") {
	LAPILLI_CHECK(role_at_least(std::nullopt, StaffRole::staff));
	LAPILLI_CHECK(!role_at_least(std::nullopt, StaffRole::manager));
	LAPILLI_CHECK(role_at_least(StaffRole::executive, StaffRole::manager));
	LAPILLI_CHECK(!capability_allowed(StaffRole::manager, StaffCapability::kill_switch));
	LAPILLI_CHECK(capability_allowed(StaffRole::manager, StaffCapability::merge_pr));
	LAPILLI_CHECK(capability_min_role(StaffCapability::knowledge_intake) == StaffRole::manager);
	LAPILLI_CHECK(capability_min_role(StaffCapability::host_shell) == StaffRole::executive);
	LAPILLI_CHECK_EQ(capabilities_for_role(StaffRole::staff).size(), std::size_t{3});
	LAPILLI_CHECK_EQ(capabilities_for_role(StaffRole::manager).size(), std::size_t{7});
	LAPILLI_CHECK_EQ(capabilities_for_role(StaffRole::executive).size(), std::size_t{9});
	LAPILLI_CHECK(parse_role("manager") == StaffRole::manager);
	LAPILLI_CHECK(!parse_role("Manager"));
	LAPILLI_CHECK(higher_role(StaffRole::staff, StaffRole::executive) == StaffRole::executive);
	LAPILLI_CHECK(higher_role(StaffRole::executive, StaffRole::manager) == StaffRole::executive);
	LAPILLI_CHECK(higher_role(std::nullopt, StaffRole::manager) == StaffRole::manager);
	LAPILLI_CHECK(higher_role(StaffRole::manager, std::nullopt) == StaffRole::manager);
	LAPILLI_CHECK(!higher_role(std::nullopt, std::nullopt));
}

LAPILLI_TEST("持ち主: platform ごとに owner / trusted / other を分け、両方に載れば owner") {
	const auto principal = sample_principal();
	LAPILLI_CHECK(resolve_input_authority(principal, Platform::discord, kOwner) == InputAuthority::owner);
	LAPILLI_CHECK(resolve_input_authority(principal, Platform::discord, kTrusted) == InputAuthority::trusted);
	LAPILLI_CHECK(resolve_input_authority(principal, Platform::discord, kOther) == InputAuthority::other);
	LAPILLI_CHECK(resolve_input_authority(principal, Platform::slack, kSlackOwner) == InputAuthority::owner);
	LAPILLI_CHECK(resolve_input_authority(principal, Platform::slack, kSlackTrusted) == InputAuthority::trusted);
	LAPILLI_CHECK(resolve_input_authority(principal, Platform::slack, kOwner) == InputAuthority::other);
	LAPILLI_CHECK(resolve_input_authority(principal, Platform::discord, kSlackOwner) == InputAuthority::other);
	LAPILLI_CHECK(resolve_input_authority(principal, Platform::discord, "  ") == InputAuthority::other);
	LAPILLI_CHECK(resolve_input_authority(principal, Platform::discord, " " + kOwner + " ") == InputAuthority::owner);
}

LAPILLI_TEST("持ち主: 形式の違う ID は信じずに rejected へ。判定器が無ければ持ち主ではない") {
	OwnerPrincipalSource source;
	source.owner_discord_ids = "abc," + kOwner + ",12";
	source.owner_slack_ids = "u-lower";
	const auto parsed = parse_owner_principal(source);
	LAPILLI_CHECK(owner_ids_of(parsed, Platform::discord) == std::vector<std::string>{kOwner});
	LAPILLI_CHECK(owner_ids_of(parsed, Platform::slack).empty());
	const std::vector<RejectedPrincipalId> expected = {
		{PrincipalField::owner_discord_ids, "abc"},
		{PrincipalField::owner_discord_ids, "12"},
		{PrincipalField::owner_slack_ids, "u-lower"},
	};
	LAPILLI_CHECK(parsed.rejected == expected);
	const auto resolver = bind_input_authority(sample_principal());
	LAPILLI_CHECK(is_owner_by(resolver, Platform::discord, kOwner));
	LAPILLI_CHECK(!is_owner_by(resolver, Platform::discord, kTrusted));
	LAPILLI_CHECK(!is_owner_by(InputAuthorityResolver{}, Platform::discord, kOwner));
	const auto unset = parse_owner_principal({});
	LAPILLI_CHECK(!has_any_owner(unset));
	LAPILLI_CHECK(resolve_input_authority(unset, Platform::discord, kOwner) == InputAuthority::other);
}

LAPILLI_TEST("持ち主の env: 4 つの変数だけを読み、未設定・形式違いを値を出さずに知らせる") {
	config::MapEnv env({{"CONCORDIA_OWNER_DISCORD_IDS", kOwner}, {"CONCORDIA_OWNER_SLACK_IDS", kSlackOwner},
		{"CONCORDIA_TRUSTED_INPUT_DISCORD_IDS", kTrusted}, {"CONCORDIA_TRUSTED_INPUT_SLACK_IDS", kSlackTrusted}});
	const auto principal = read_owner_principal(env);
	LAPILLI_CHECK(resolve_input_authority(principal, Platform::slack, kSlackTrusted) == InputAuthority::trusted);
	LAPILLI_CHECK(resolve_input_authority(principal, Platform::discord, kOwner) == InputAuthority::owner);

	std::vector<std::string> warnings;
	const auto warn = [&warnings](const std::string& message) { warnings.push_back(message); };
	const auto bad = load_owner_principal(config::MapEnv({{"CONCORDIA_OWNER_DISCORD_IDS", "not-an-id"}}), warn);
	LAPILLI_CHECK(!has_any_owner(bad));
	const auto has = [&warnings](std::string_view text) {
		return std::any_of(warnings.begin(), warnings.end(), [text](const std::string& m) { return m.find(text) != std::string::npos; });
	};
	LAPILLI_CHECK(has("CONCORDIA_OWNER_DISCORD_IDS has an invalid user id"));
	LAPILLI_CHECK(has("fail-closed"));
	LAPILLI_CHECK(!has("not-an-id"));
	warnings.clear();
	load_owner_principal(config::MapEnv({{"CONCORDIA_OWNER_DISCORD_IDS", kOwner}}), warn);
	LAPILLI_CHECK(warnings.empty());
}

LAPILLI_TEST("capability: converse 以外は持ち主だけ。役職は可否に効かない") {
	const auto authority = bind_input_authority(sample_principal());
	const auto unset = bind_input_authority(parse_owner_principal({}));
	for (const auto capability : kStaffCapabilities) {
		if (!is_owner_only_capability(capability)) {
			LAPILLI_CHECK(capability == StaffCapability::converse);
			LAPILLI_CHECK(capability_min_role(capability) == StaffRole::staff);
			for (const auto& user : {kOwner, kTrusted, kOther}) {
				LAPILLI_CHECK(decide_staff_capability(authority, Platform::discord, user, capability).allowed);
			}
			LAPILLI_CHECK(decide_staff_capability(unset, Platform::discord, kOwner, capability).allowed);
			continue;
		}
		for (const std::optional<StaffRole> role : {std::optional<StaffRole>(), std::optional(StaffRole::staff),
				 std::optional(StaffRole::manager), std::optional(StaffRole::executive)}) {
			const auto owner = authorize_staff_capability(role, authority, Platform::discord, kOwner, capability);
			LAPILLI_CHECK(owner.allowed);
			LAPILLI_CHECK(owner.role == role);
			LAPILLI_CHECK_EQ(owner.detail, std::string("authorized (owner)"));
			for (const auto& user : {kTrusted, kOther}) {
				const auto refused = authorize_staff_capability(StaffRole::executive, authority, Platform::discord, user, capability);
				LAPILLI_CHECK(!refused.allowed);
				LAPILLI_CHECK(refused.detail.find("owner") != std::string::npos);
			}
			LAPILLI_CHECK(!decide_staff_capability(unset, Platform::discord, kOwner, capability).allowed);
			LAPILLI_CHECK(!decide_staff_capability(unset, Platform::slack, kSlackOwner, capability).allowed);
		}
	}
	LAPILLI_CHECK(decide_staff_capability(authority, Platform::slack, kSlackOwner, StaffCapability::session_spawn).allowed);
	LAPILLI_CHECK(!decide_staff_capability(authority, Platform::slack, kOwner, StaffCapability::session_spawn).allowed);
	LAPILLI_CHECK_EQ(decide_staff_capability(authority, Platform::discord, kOther, StaffCapability::merge_pr).detail,
		std::string("PR のマージ is limited to the owner of this Concordia; requester is not the owner"));
}

LAPILLI_TEST("本社の名簿: manager / executive の正しい行だけを読み、壊れた値は空") {
	const std::string neco = "905235114026467350";
	const auto parsed = parse_hq_staff_roles(std::string(R"([
		{"platform":"discord","user_id":"905235114026467350","role":"executive"},
		{"platform":"discord","user_id":"1","role":"staff"},
		{"platform":"irc","user_id":"2","role":"manager"},
		{"platform":"slack","user_id":"","role":"manager"}])"));
	const std::vector<HqStaffRole> expected_rows = {{Platform::discord, neco, StaffRole::executive}};
	LAPILLI_CHECK(parsed == expected_rows);
	LAPILLI_CHECK(parse_hq_staff_roles(std::string("broken")).empty());
	LAPILLI_CHECK(parse_hq_staff_roles(std::nullopt).empty());
	LAPILLI_CHECK(parse_hq_staff_roles(std::string("{}")).empty());
	const std::vector<HqStaffRole> roles = {{Platform::discord, neco, StaffRole::manager}};
	LAPILLI_CHECK(hq_role_of(roles, Platform::discord, neco) == StaffRole::manager);
	LAPILLI_CHECK(!hq_role_of(roles, Platform::slack, neco));
	const std::string kExpect1 = R"j([{"platform":"discord","user_id":"905235114026467350","role":"manager"}])j";
	LAPILLI_CHECK_EQ(serialize_hq_staff_roles(roles), kExpect1);
}

LAPILLI_TEST("名簿: touch は役職を上書きせず、空の名前で既存の名前を潰さない") {
	std::int64_t now = 1000;
	StaffRepository repo(memory_db(), [&now] { return now; });
	const auto first = repo.touch({Platform::discord, " u1 ", "Neco", "neco@guild"});
	LAPILLI_CHECK(first.has_value());
	LAPILLI_CHECK_EQ(first->platform_user_id, std::string("u1"));
	LAPILLI_CHECK(first->role == StaffRole::staff);
	LAPILLI_CHECK_EQ(first->first_seen_at, std::int64_t{1000});
	LAPILLI_CHECK(repo.update(Platform::discord, "u1", {StaffRole::manager, std::nullopt}).has_value());
	now = 2000;
	const auto again = repo.touch({Platform::discord, "u1", "", "  "});
	LAPILLI_CHECK(again->role == StaffRole::manager);
	LAPILLI_CHECK_EQ(again->display_name, std::string("Neco"));
	LAPILLI_CHECK_EQ(again->profile_name, std::string("neco@guild"));
	LAPILLI_CHECK_EQ(again->last_seen_at, std::int64_t{2000});
	LAPILLI_CHECK_EQ(again->first_seen_at, std::int64_t{1000});
	LAPILLI_CHECK(!repo.touch({Platform::discord, "  ", "", ""}));
	LAPILLI_CHECK(!repo.update(Platform::slack, "u1", {StaffRole::executive, std::nullopt}));
}

LAPILLI_TEST("名簿: 手動登録・件数・削除。役職の列の想定外の値は staff に丸める") {
	auto db = memory_db();
	lapilli::sqlite::OpenOptions options;
	StaffRepository repo(std::move(db), [] { return std::int64_t{5}; });
	const auto created = repo.upsert_manual({Platform::slack, "U1", "", ""}, StaffRole::executive, std::string("boss"));
	LAPILLI_CHECK(created->role == StaffRole::executive);
	LAPILLI_CHECK_EQ(created->note, std::string("boss"));
	const auto kept_note = repo.upsert_manual({Platform::slack, "U1", "", ""}, StaffRole::manager, std::nullopt);
	LAPILLI_CHECK(kept_note->role == StaffRole::manager);
	LAPILLI_CHECK_EQ(kept_note->note, std::string("boss"));
	repo.touch({Platform::discord, "d1", "", ""});
	auto counts = repo.counts();
	LAPILLI_CHECK_EQ(counts[Platform::slack][1], std::int64_t{1});
	LAPILLI_CHECK_EQ(counts[Platform::discord][0], std::int64_t{1});
	LAPILLI_CHECK_EQ(repo.count_by_capability(Platform::slack, StaffCapability::merge_pr), std::int64_t{1});
	LAPILLI_CHECK_EQ(repo.count_by_capability(Platform::slack, StaffCapability::kill_switch), std::int64_t{0});
	LAPILLI_CHECK_EQ(repo.list(Platform::discord).size(), std::size_t{1});
	LAPILLI_CHECK_EQ(repo.list().size(), std::size_t{2});
	LAPILLI_CHECK(repo.remove(Platform::slack, " U1 "));
	LAPILLI_CHECK(!repo.remove(Platform::slack, "U1"));
	LAPILLI_CHECK(!repo.role_of(Platform::slack, "U1"));
}

LAPILLI_TEST("名簿: 役職の列の想定外の値は staff、本社の役職は schema_meta から高いほうを取る") {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	const auto path = std::string(":memory:");
	auto db = Database::open(path, options);
	ensure_staff_schema(db);
	db.exec("INSERT INTO staff_members VALUES ('discord','odd','','','admin','',1,1,1)");
	db.exec("INSERT INTO staff_members VALUES ('irc','x','','','manager','',1,1,1)");
	db.exec("CREATE TABLE schema_meta (key TEXT PRIMARY KEY, value TEXT NOT NULL)");
	db.exec(R"(INSERT INTO schema_meta VALUES ('federation.site.hq_staff_roles','[{"platform":"discord","user_id":"hq","role":"manager"}]'))");
	StaffRepository repo(std::move(db));
	LAPILLI_CHECK(repo.find(Platform::discord, "odd")->role == StaffRole::staff);
	LAPILLI_CHECK(repo.role_of(Platform::discord, "odd") == StaffRole::staff);
	//拠点の名簿に無くても本社の役職で上がる
	LAPILLI_CHECK(repo.role_of(Platform::discord, "hq") == StaffRole::manager);
	LAPILLI_CHECK(!repo.role_of(Platform::slack, "hq"));
	//platform が想定外の行は名簿に出さない
	LAPILLI_CHECK_EQ(repo.list().size(), std::size_t{1});
}

LAPILLI_TEST("名簿の表: 足りない列があれば起動しない") {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	auto db = Database::open(":memory:", options);
	db.exec("CREATE TABLE staff_members (platform TEXT, platform_user_id TEXT)");
	LAPILLI_CHECK_THROWS_AS(ensure_staff_schema(db), StaffSchemaError);
}

LAPILLI_TEST("/v1/staff の GET は名簿・件数・凡例を返し、知らない platform は 400") {
	StaffRepository repo(memory_db(), [] { return std::int64_t{7}; });
	repo.upsert_manual({Platform::discord, "d1", "Neco", ""}, StaffRole::executive, std::nullopt);
	http::StaffRouteDeps deps{&repo, {}};
	const auto response = http::handle_staff(deps, request("GET", "/v1/staff"), http::RequestContext{});
	LAPILLI_CHECK(response.has_value());
	LAPILLI_CHECK_EQ(response->status, 200);
	const auto body = body_of(*response);
	LAPILLI_CHECK_EQ(body["members"].size(), std::size_t{1});
	const std::string kExpect2 = R"j({"platform":"discord","platform_user_id":"d1","display_name":"Neco","profile_name":"","role":"executive","note":"","first_seen_at":7,"last_seen_at":7,"updated_at":7})j";
	LAPILLI_CHECK_EQ(lapilli::json::stringify(body["members"][0]),
		kExpect2);
	const std::string kExpect3 = R"j({"discord":{"staff":0,"manager":0,"executive":1},"slack":{"staff":0,"manager":0,"executive":0}})j";
	LAPILLI_CHECK_EQ(lapilli::json::stringify(body["counts"]),
		kExpect3);
	LAPILLI_CHECK(body["has_executive"].get<bool>());
	LAPILLI_CHECK_EQ(body["roles"].size(), std::size_t{3});
	LAPILLI_CHECK_EQ(body["roles"][1]["label"].get<std::string>(), std::string("管理職"));
	LAPILLI_CHECK_EQ(body["capabilities"].size(), std::size_t{9});
	const std::string kExpect4 = R"j({"capability":"kill_switch","label":"キルスイッチ (サービス起動・再起動)","min_role":"executive","min_role_label":"執行役員","owner_only":true})j";
	LAPILLI_CHECK_EQ(lapilli::json::stringify(body["capabilities"][6]),
		kExpect4);
	LAPILLI_CHECK(!body["capabilities"][0]["owner_only"].get<bool>());

	const auto slack = http::handle_staff(deps, request("GET", "/v1/staff?platform=slack"), http::RequestContext{});
	LAPILLI_CHECK_EQ(body_of(*slack)["members"].size(), std::size_t{0});
	const auto bad = http::handle_staff(deps, request("GET", "/v1/staff?platform=irc"), http::RequestContext{});
	LAPILLI_CHECK_EQ(bad->status, 400);
	const std::string kExpect5 = R"j({"error":"invalid_platform"})j";
	LAPILLI_CHECK_EQ(bad->body, kExpect5);
	LAPILLI_CHECK(!http::handle_staff(deps, request("GET", "/v1/staffing"), http::RequestContext{}));
	LAPILLI_CHECK_EQ(http::handle_staff(http::StaffRouteDeps{}, request("GET", "/v1/staff"), http::RequestContext{})->status, 503);
}

LAPILLI_TEST("/v1/staff の更新は管理トークンが要る (未設定 403・無し 401・不一致 403)。platform の検査より先に断る") {
	StaffRepository repo(memory_db());
	http::StaffRouteDeps deps{&repo, {}};
	const std::string create = R"({"platform":"discord","platform_user_id":"u1","role":"manager"})";
	const auto not_configured = http::handle_staff(deps, request("POST", "/v1/staff", create), admin_context(web_sso::AdminActor::NotConfigured));
	LAPILLI_CHECK_EQ(not_configured->status, 403);
	LAPILLI_CHECK_EQ(body_of(*not_configured)["error"].get<std::string>(), std::string("admin_token_not_configured"));
	const auto missing = http::handle_staff(deps, request("PATCH", "/v1/staff/irc/u1", "{}"), admin_context(web_sso::AdminActor::Missing));
	LAPILLI_CHECK_EQ(missing->status, 401);
	const std::string kExpect6 = R"j({"error":"admin_token_required","reason":"ヘッダー x-concordia-admin-token に管理トークンを付けてください。"})j";
	LAPILLI_CHECK_EQ(lapilli::json::stringify(body_of(*missing)),
		kExpect6);
	const auto mismatch = http::handle_staff(deps, request("DELETE", "/v1/staff/discord/u1"), admin_context(web_sso::AdminActor::Mismatch));
	LAPILLI_CHECK_EQ(mismatch->status, 403);
	LAPILLI_CHECK_EQ(body_of(*mismatch)["error"].get<std::string>(), std::string("admin_token_mismatch"));
	LAPILLI_CHECK(repo.list().empty());
	//読み取りはトークン無しで通る
	LAPILLI_CHECK_EQ(http::handle_staff(deps, request("GET", "/v1/staff"), admin_context(web_sso::AdminActor::Missing))->status, 200);
}

LAPILLI_TEST("/v1/staff の登録・更新・削除と、役職が変わりうるときだけの通知") {
	StaffRepository repo(memory_db());
	std::vector<Platform> changed;
	http::StaffRouteDeps deps{&repo, [&changed](Platform p) { changed.push_back(p); }};
	const auto created = http::handle_staff(deps,
		request("POST", "/v1/staff", R"({"platform":"discord","platform_user_id":"  user-1 ","role":"manager","extra":1})"), admin_context());
	LAPILLI_CHECK_EQ(created->status, 201);
	LAPILLI_CHECK_EQ(body_of(*created)["member"]["platform_user_id"].get<std::string>(), std::string("user-1"));
	const auto note_only = http::handle_staff(deps, request("PATCH", "/v1/staff/discord/user-1", R"({"note":"note-only update"})"), admin_context());
	LAPILLI_CHECK_EQ(note_only->status, 200);
	LAPILLI_CHECK_EQ(body_of(*note_only)["member"]["note"].get<std::string>(), std::string("note-only update"));
	const auto role = http::handle_staff(deps, request("PATCH", "/v1/staff/discord/user-1", R"({"role":"staff"})"), admin_context());
	LAPILLI_CHECK_EQ(body_of(*role)["member"]["role"].get<std::string>(), std::string("staff"));
	const auto removed = http::handle_staff(deps, request("DELETE", "/v1/staff/discord/user-1"), admin_context());
	const std::string kExpect7 = R"j({"ok":true})j";
	LAPILLI_CHECK_EQ(removed->body, kExpect7);
	LAPILLI_CHECK_EQ(changed.size(), std::size_t{3});
	const auto gone = http::handle_staff(deps, request("DELETE", "/v1/staff/discord/user-1"), admin_context());
	LAPILLI_CHECK_EQ(gone->status, 404);
	const std::string kExpect8 = R"j({"ok":false})j";
	LAPILLI_CHECK_EQ(gone->body, kExpect8);
	LAPILLI_CHECK_EQ(http::handle_staff(deps, request("PATCH", "/v1/staff/discord/nobody", R"({"role":"staff"})"), admin_context())->status, 404);
	const std::string kExpect9 = R"j({"error":"invalid_platform"})j";
	LAPILLI_CHECK_EQ(http::handle_staff(deps, request("PATCH", "/v1/staff/irc/u", R"({"role":"staff"})"), admin_context())->body,
		kExpect9);
	LAPILLI_CHECK_EQ(changed.size(), std::size_t{3});
	//% を含む ID は path で一度だけ読み替える。読めない % はそのまま
	http::handle_staff(deps, request("POST", "/v1/staff", R"({"platform":"slack","platform_user_id":"a%zz","role":"staff"})"), admin_context());
	LAPILLI_CHECK_EQ(http::handle_staff(deps, request("DELETE", "/v1/staff/slack/a%zz"), admin_context())->status, 200);
	LAPILLI_CHECK_EQ(http::handle_staff(deps, request("PUT", "/v1/staff/slack/a"), admin_context())->status, 404);
	LAPILLI_CHECK_EQ(http::handle_staff(deps, request("DELETE", "/v1/staff/slack/a/b"), admin_context())->status, 404);
}

LAPILLI_TEST("/v1/staff の入力の検査は zod v3 の flatten() と同じ形") {
	StaffRepository repo(memory_db());
	http::StaffRouteDeps deps{&repo, {}};
	const auto post = [&](const std::string& body) {
		return lapilli::json::stringify(body_of(*http::handle_staff(deps, request("POST", "/v1/staff", body), admin_context())));
	};
	const std::string kExpect10 = R"j({"error":"invalid_body","detail":{"formErrors":["Expected object, received null"],"fieldErrors":{}}})j";
	LAPILLI_CHECK_EQ(post("not json"),
		kExpect10);
	const std::string kExpect11 = R"j({"error":"invalid_body","detail":{"formErrors":["Expected object, received array"],"fieldErrors":{}}})j";
	LAPILLI_CHECK_EQ(post("[]"),
		kExpect11);
	const std::string kExpect12 = R"j({"error":"invalid_body","detail":{"formErrors":[],"fieldErrors":{"platform":["Invalid enum value. Expected 'discord' | 'slack', received 'irc'"],"platform_user_id":["String must contain at least 1 character(s)"],"role":["Expected 'staff' | 'manager' | 'executive', received number"]}}})j";
	LAPILLI_CHECK_EQ(post(R"({"platform":"irc","platform_user_id":"   ","role":1})"),
		kExpect12);
	const std::string kExpect13 = R"j({"error":"invalid_body","detail":{"formErrors":[],"fieldErrors":{"platform":["Required"],"platform_user_id":["Expected string, received number"],"role":["Required"]}}})j";
	LAPILLI_CHECK_EQ(post(R"({"platform_user_id":5})"),
		kExpect13);
	const std::string kExpect14 = R"j({"error":"invalid_body","detail":{"formErrors":[],"fieldErrors":{"platform_user_id":["String must contain at most 64 character(s)"]}}})j";
	LAPILLI_CHECK_EQ(post(R"({"platform":"slack","platform_user_id":")" + std::string(65, 'x') + R"(","role":"staff"})"),
		kExpect14);
	const auto patch = http::handle_staff(deps, request("PATCH", "/v1/staff/discord/u1", "{}"), admin_context());
	const std::string kExpect15 = R"j({"error":"invalid_body","detail":{"formErrors":["role or note is required"],"fieldErrors":{}}})j";
	LAPILLI_CHECK_EQ(lapilli::json::stringify(body_of(*patch)),
		kExpect15);
}

LAPILLI_TEST("Access は管理トークンの照合の結果を要求ごとに渡す") {
	http::AccessOptions options;
	options.admin_token = std::string("secret");
	http::Access access(options);
	auto none = request("GET", "/v1/staff");
	LAPILLI_CHECK(access.resolve(none).context.admin_actor == web_sso::AdminActor::Missing);
	auto wrong = request("GET", "/v1/staff");
	wrong.headers.emplace_back("x-concordia-admin-token", "nope");
	LAPILLI_CHECK(access.resolve(wrong).context.admin_actor == web_sso::AdminActor::Mismatch);
	auto good = request("GET", "/v1/staff");
	good.headers.emplace_back("x-concordia-admin-token", " secret ");
	LAPILLI_CHECK(access.resolve(good).context.admin_actor == web_sso::AdminActor::Allowed);
	http::Access unset{http::AccessOptions{}};
	LAPILLI_CHECK(unset.resolve(good).context.admin_actor == web_sso::AdminActor::NotConfigured);
}
