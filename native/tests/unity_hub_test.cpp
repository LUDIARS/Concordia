// GLab-UnityHub を TS 版の期待値 (parity/tools/unity_hub.mjs) と突き合わせる (計画の決定 67)。
#include "settings_support.hpp"
#include "shared/iso_time.hpp"
#include "unity_hub/config.hpp"
#include "unity_hub/session.hpp"
#include "unity_hub/token_command.hpp"

#include <lapilli/test/check.hpp>

#include <lapilli/text.hpp>

#include <algorithm>
#include <fstream>

using namespace concordia;
using namespace concordia::unity_hub;
using test::load_fixture;
using test::same;
using test::TempDb;

namespace {

const Json& fixture() {
	static const auto value = load_fixture("unity_hub.json");
	return value;
}

std::optional<std::string> text(const Json& row, const char* name) { return org::text_of(row, name); }

//例外の code と文言。投げなければ値
template <class Run>
Json outcome(Run run) {
	try {
		return Json{{"value", run()}};
	} catch (const HubError& error) {
		return Json{{"code", name_of(error.code)}, {"message", error.what()}};
	}
}

Origin origin_of(const Json& row) { return {text(row, "cfCountry"), text(row, "cfConnectingIp"), text(row, "remoteAddress")}; }

Json config_json(const HubConfig& c) {
	Json boards = Json::array();
	for (const auto& b : c.boards) {
		boards.push_back(Json{{"id", b.id}, {"name", b.name}, {"dataSourceId", b.data_source_id}, {"credentialKey", b.credential_key},
			{"properties", Json{{"title", b.title_property}, {"status", b.status_property}, {"statusType", b.status_type}, {"assignees", org::or_null(b.assignees_property)},
							   {"due", org::or_null(b.due_property)}}}});
	}
	Json specs = Json::array();
	for (const auto& s : c.spec_repos) specs.push_back(Json{{"repo", s.repo}, {"project", s.project}, {"praeformaProjectId", s.praeforma_project_id}});
	Json projects = Json::array();
	for (const auto& p : c.projects) projects.push_back(Json{{"code", p.code}, {"breviariumProject", p.breviarium_project}, {"actioProject", p.actio_project}});
	return Json{{"guildId", org::or_null(c.guild_id)}, {"port", c.port ? Json(*c.port) : Json(nullptr)}, {"allowedCountries", c.allowed_countries},
		{"geoPolicy", name_of(c.geo_policy)}, {"notifyUserId", org::or_null(c.notify_user_id)}, {"bugReportChannelId", org::or_null(c.bug_report_channel_id)},
		{"notionBoards", boards}, {"melpomeneRepos", c.report_repos}, {"specRepos", specs}, {"projects", projects}, {"actioUsers", c.actio_users},
		{"actioWebUrl", org::or_null(c.actio_web_url)}, {"praeformaWebUrl", org::or_null(c.praeforma_web_url)}, {"dbPath", c.db_path.generic_string()}};
}

PullRequest pull_request(const Json& row) {
	return {*text(row, "repo"), row.at("number").get<std::int64_t>(), *text(row, "headSha"), *text(row, "title"), *text(row, "url"), row.at("draft").get<bool>()};
}

//TS 版の偽物と同じ答えを返し、尋ねた中身を残す世界
struct World final : GuildPort {
	const Json& given = fixture().at("world");
	std::int64_t now = *shared::parse_iso_ms("2026-12-24T00:00:00.000Z");
	std::map<std::string, std::string> members = given.at("members").get<std::map<std::string, std::string>>();
	bool down = false;
	Json upstream;
	Json asked = Json::array();
	std::map<std::string, std::string> outcomes;	//名前だけ

	const Json* find(const std::string& key) const {
		const auto it = upstream.find(key);
		return it == upstream.end() ? nullptr : &*it;
	}
	const Json& answer(const std::string& key) const {
		if (const auto* found = find(key)) return *found;
		throw std::runtime_error("unreachable");
	}
	void up() const {
		if (down) throw HubError(ErrorCode::upstream_unavailable, "Discord is unavailable");
	}

	lapilli::http::ClientResponse fetch(const lapilli::http::ClientRequest& request) {
		Json headers = Json::object();
		for (const auto& [name, value] : request.headers) {
			if (name == "authorization" || name == "notion-version" || name == "origin") headers[name] = value;
		}
		const auto key = request.method + " " + request.url;
		asked.push_back(Json{{"http", key}, {"headers", headers}, {"body", request.body.empty() ? Json(nullptr) : lapilli::json::parse(request.body)}});
		const auto& found = answer(key);
		lapilli::http::ClientResponse out;
		out.status = found.value("status", 200);
		const auto body = found.value("body", Json::object());
		out.body = body.is_string() ? body.get<std::string>() : lapilli::json::stringify(body);
		return out;
	}
	std::string gh(std::vector<std::string> args) {
		Json body;
		if (const auto at = std::find(args.begin(), args.end(), "--body-file"); at != args.end()) {
			std::ifstream in(*(at + 1), std::ios::binary);
			body = std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			*(at + 1) = "<file>";
		}
		asked.push_back(Json{{"gh", args}, {"body", body}});
		std::string key = "gh";
		for (const auto& arg : args) key += " " + arg;
		const auto* found = find(key);
		if (!found) throw pr::GhError("gh failed");
		return found->get<std::string>();
	}
	Json actio(const actio::Binding& binding, const std::string& method, const std::string& path, const std::optional<Json>& body) {
		const auto key = binding.project_id + " " + method + " " + path;
		asked.push_back(Json{{"actio", key}, {"body", body.value_or(Json(nullptr))}});
		return answer("actio " + key);
	}
	std::optional<actio::Binding> binding(const std::string& project) const {
		const auto& all = given.at("bindings");
		const auto it = all.find(project);
		if (it == all.end()) return std::nullopt;
		actio::Binding out;
		out.project = *text(*it, "project");
		out.project_id = *text(*it, "projectId");
		out.team_id = text(*it, "teamId");
		return out;
	}

	std::optional<Member> member(const std::string& id) override {
		up();
		const auto it = members.find(id);
		return it == members.end() ? std::nullopt : std::optional(Member{id, it->second, "https://cdn/" + id});
	}
	std::vector<Json> channels() override {
		up();
		return given.at("channels").get<std::vector<Json>>();
	}
	std::optional<ChannelAccess> access(const std::string& user, const std::string& channel) override {
		up();
		const auto& all = given.at("access");
		const auto it = all.find(channel);
		if (it == all.end()) return std::nullopt;
		if (!members.contains(user)) return ChannelAccess{};
		return ChannelAccess{it->at("view").get<bool>(), it->at("readHistory").get<bool>(), it->at("send").get<bool>(), it->at("react").get<bool>()};
	}
	std::vector<Json> messages(const std::string& channel, const std::optional<std::string>& before, int limit) override {
		asked.push_back(Json{{"discord", "messages"}, {"channel", channel}, {"before", org::or_null(before)}, {"limit", limit}});
		return given.at("messages").get<std::vector<Json>>();
	}
	std::string post_as(const Member& who, const std::string& channel, const std::string& content, const std::optional<std::string>& reply_to) override {
		asked.push_back(Json{{"discord", "post"}, {"member", who.user_id}, {"channel", channel}, {"content", content}, {"replyTo", org::or_null(reply_to)}});
		return "700";
	}
	void react(const std::string& channel, const std::string& message, const std::string& emoji) override {
		asked.push_back(Json{{"discord", "react"}, {"channel", channel}, {"message", message}, {"emoji", emoji}});
	}
	std::vector<LogLink> upload_logs(const std::string& title, const Member& reporter, const std::vector<LogFile>& files) override {
		Json shown = Json::array();
		std::vector<LogLink> out;
		for (const auto& file : files) {
			shown.push_back(Json{{"name", file.name}, {"base64", lapilli::crypto::base64_encode(file.content)}});
			out.push_back({file.name, "https://cdn/" + file.name});
		}
		asked.push_back(Json{{"discord", "logs"}, {"title", title}, {"member", reporter.user_id}, {"files", shown}});
		return out;
	}
	void notify_overseas(const OverseasNotice& n) override {
		asked.push_back(Json{{"discord", "overseas"}, {"label", org::or_null(n.token_label)}, {"user", n.user_id}, {"country", org::or_null(n.country)},
			{"ip", org::or_null(n.masked_ip)}, {"policy", n.policy}, {"blocked", n.blocked}});
		if (down) throw std::runtime_error("down");
	}
};

struct Bench {
	World world;
	TempDb directory;
	std::string path = directory.dir + "/hub.sqlite";
	int ids = 0;
	int randoms = 0;
	std::function<std::int64_t()> now = [this] { return world.now; };
	std::function<std::string()> uuid = [this] {
		const auto n = std::to_string(++ids);
		return "00000000-0000-4000-8000-" + std::string(12 - n.size(), '0') + n;
	};
	std::function<void(const std::string&)> quiet = [](const std::string&) {};
	HubConfig config = resolve_config(world.given.at("section"), config::MapEnv(), "/work");
	std::unique_ptr<HubStore> store = HubStore::open(path, true, now, quiet);
	Fetch fetch = [this](const lapilli::http::ClientRequest& request) { return world.fetch(request); };
	ServiceHttp services{[this](const std::string& code) -> std::optional<excubitor::Service> {
							 excubitor::Service out;
							 out.code = code;
							 out.port = world.given.at("services").at(code).get<int>();
							 return out;
						 },
		fetch};
	Praeforma praeforma{services, config.praeforma_web_url};
	NotionBoards boards{config.boards, [this](const std::string& name) { return text(world.given.at("env"), name.c_str()); }, fetch};
	GithubIssues github{[this](const std::vector<std::string>& args, std::chrono::milliseconds, std::size_t) { return world.gh(args); }};
	std::vector<std::string> codes = column(&HubProject::code);
	ActioSprints sprints{[this](const actio::Binding& b, const std::string& method, const std::string& path, const std::optional<Json>& body) {
							 return world.actio(b, method, path, body);
						 },
		[this](const std::string& project) { return world.binding(project); }, codes, config.actio_web_url};
	SpecDrafts specs{{store.get(), &praeforma, &github, config.spec_repos, now, uuid, quiet}};
	Methods methods{{*config.guild_id, codes, column(&HubProject::breviarium_project), config.actio_users, config.report_repos, store.get(), &world, &services, &boards,
		&sprints, &specs, &github}};
	Authenticator authenticator{*store, [this](const std::string& id) { return world.member(id); }, now};
	Registry registry;
	GeoGuard block{{{"JP"}, GeoPolicy::block, store.get(), &world, now, quiet}};
	GeoGuard monitor{{{"JP"}, GeoPolicy::monitor, store.get(), &world, now, quiet}};
	SessionDeps strict{&authenticator, &block, &registry, &methods, store.get(), now};
	SessionDeps relaxed{&authenticator, &monitor, &registry, &methods, store.get(), now};
	ReportEndpoint reports{strict};
	notify::SlashCommand command = token_command(std::make_shared<TokenDesk>(
		TokenDesk::Deps{store.get(), *config.guild_id, now, uuid, [this](std::size_t size) { return std::string(size, static_cast<char>(++randoms)); }}));

	struct Peer {
		std::shared_ptr<Session> session;
		Json sent = Json::array();
		Json closed;
	};
	std::map<std::string, Peer> peers;

	std::vector<std::string> column(std::string HubProject::* field) const {
		std::vector<std::string> out;
		for (const auto& project : config.projects) out.push_back(project.*field);
		return out;
	}
	Json view() {
		Json out = Json::object();
		for (auto& [name, peer] : peers) {
			if (!peer.sent.empty() || !peer.closed.is_null()) out[name] = Json{{"sent", peer.sent}, {"closed", peer.closed}};
			peer.sent = Json::array();
			peer.closed = nullptr;
		}
		return out;
	}
	std::string user(const Json& step) const { return world.given.at("users").at(*text(step, "who")).get<std::string>(); }

	Json run(const Json& step) {
		world.now += step.value("after", std::int64_t{1000});
		world.upstream = step.value("upstream", Json::object());
		world.down = step.value("discord_down", false);
		world.asked = Json::array();
		const auto op = *text(step, "op");
		if (op == "token") {
			notify::InteractionContext context;
			context.user_id = user(step);
			context.guild_id = step.contains("guild") ? text(step, "guild") : config.guild_id;
			Json sub{{"name", step.at("sub")}, {"type", 1}, {"options", Json::array()}};
			if (const auto arg = text(step, "arg")) sub["options"].push_back(Json{{"name", "x"}, {"value", *arg}});
			context.options = Json::array({sub});
			const auto reply = command.run(context);
			LAPILLI_CHECK(reply.ephemeral);
			return Json{{"reply", reply.content}};
		}
		if (op == "job") return Json{{"value", step.contains("enqueue") ? store->enqueue_job(pull_request(step.at("enqueue"))) : specs.process_next()}};
		if (op == "report") {
			const auto reply = reports.handle(origin(step), text(step, "authorization"), *text(step, "posted"));
			return Json{{"status", reply.status}, {"body", reply.body}};
		}
		if (op == "calliope") {
			auto db = lapilli::sqlite::Database::open(path);
			auto statement = db.prepare("INSERT INTO glab_unity_calliope (project, payload, generated_at) VALUES (?, ?, ?)");
			const auto& product = step.at("product");
			statement.bind_all(*text(product, "project"), lapilli::json::stringify(product), *text(product, "generatedAt"));
			statement.run();
			return Json::object();
		}
		if (op == "leave") {
			world.members.erase(user(step));
			registry.close_user(user(step));
		} else if (op == "ended") {
			const auto since = world.now - step.at("back").get<std::int64_t>();
			registry.close_tokens(store->revoked_between(since), "token revoked");
			registry.close_tokens(store->expired_between(since, world.now), "token expired");
		} else if (op == "message") {
			registry.deliver(*text(step, "channel"), world.given.at("messages").front(), methods);
		} else {
			auto& peer = peers[*text(step, "name")];
			if (op == "open") {
				peer.session = std::make_shared<Session>(step.contains("policy") ? relaxed : strict,
					Session::Socket{[&peer](const std::string& sent) { peer.sent.push_back(lapilli::json::parse(sent)); },
						[&peer](int code, const std::string& reason) { peer.closed = Json{{"code", code}, {"reason", reason}}; }},
					origin(step), text(step, "authorization"));
				peer.session->start();
			}
			if (op == "timeout") peer.session->auth_timed_out();
			if (op == "gone") peer.session->closed();
			if (op == "frame") peer.session->receive(step.contains("text") ? *text(step, "text") : lapilli::json::stringify(step.at("frame")), step.value("binary", false));
		}
		return Json{{"state", view()}};
	}
	static Origin origin(const Json& step) { return step.contains("origin") ? origin_of(step.at("origin")) : Origin{"JP", "203.0.113.9", "127.0.0.1"}; }

	Json dump() {
		auto db = lapilli::sqlite::Database::open(path);
		org::Store reader(std::move(db), {});
		Json out = Json::object();
		for (const auto& [table, columns] : fixture().at("tables").items()) {
			std::vector<std::string> integers;
			for (const auto& column : columns) {
				if (column.at("type") == "INTEGER") integers.push_back(column.at("name").get<std::string>());
			}
			out[table] = reader.read([&](org::Tx& tx) {
				return tx.query("SELECT * FROM " + table + " ORDER BY " + (table == "glab_unity_calliope" ? "project" : "id"), {}, integers);
			});
		}
		return out;
	}
};

} // namespace

LAPILLI_TEST("規約と場所の判定が TS 版と同じ") {
	for (const auto& row : fixture().at("frames")) {
		const auto f = parse_frame(row.at("text").get<std::string>());
		const char* kind = f.kind == Frame::Kind::request ? "request" : f.kind == Frame::Kind::auth ? "auth" : "invalid";
		const Json detail = f.kind == Frame::Kind::request ? Json{{"type", f.type}, {"payload", f.payload}} : f.kind == Frame::Kind::auth ? Json(f.token) : Json(f.problem);
		LAPILLI_CHECK(same(Json{{"text", row.at("text")}, {"kind", kind}, {"id", org::or_null(f.id)}, {"detail", detail}}, row, "frame"));
	}
	LAPILLI_CHECK(same(method_names(), fixture().at("methods"), "methods"));
	for (const auto& row : fixture().at("payloads")) {
		auto actual = outcome([&] { return check_payload(row.at("method").get<std::string>(), row.at("payload")); });
		actual.erase("code");
		actual["method"] = row.at("method");
		actual["payload"] = row.at("payload");
		LAPILLI_CHECK(same(actual, row, "payload"));
	}
	for (const auto& row : fixture().at("geo")) {
		const auto& input = row.at("input");
		const auto v = evaluate_geo(origin_of(input), input.at("allowedCountries").get<std::vector<std::string>>(), parse_geo_policy(*text(input, "policy")));
		LAPILLI_CHECK(same(Json{{"allow", v.allow}, {"reason", name_of(v.reason)}, {"overseas", v.overseas}, {"country", org::or_null(v.country)},
							   {"maskedIp", org::or_null(v.masked_ip)}}, row.at("verdict"), "geo " + input.dump()));
	}
	for (const auto& row : fixture().at("addresses")) {
		const auto address = text(row, "text");
		LAPILLI_CHECK(same(Json{{"text", row.at("text")}, {"loopback", is_loopback(address)}, {"masked", org::or_null(mask_ip(address))}}, row, "address"));
	}
	for (const auto& row : fixture().at("countries")) LAPILLI_CHECK(same(parse_allowed_countries(*text(row, "text")), row.at("list"), "countries"));
	for (const auto& row : fixture().at("policies")) LAPILLI_CHECK(name_of(parse_geo_policy(*text(row, "text"))) == *text(row, "policy"));
	for (const auto& row : fixture().at("labels")) LAPILLI_CHECK(same(org::or_null(clean_label(text(row, "text"))), row.at("label"), "label"));
	for (const auto& row : fixture().at("bearers")) LAPILLI_CHECK(same(org::or_null(bearer_token(text(row, "text"))), row.at("token"), "bearer " + row.dump()));
	for (const auto& row : fixture().at("tokens")) {
		LAPILLI_CHECK(is_well_formed_token(*text(row, "text")) == row.at("ok").get<bool>());
		LAPILLI_CHECK(hash_of_token(*text(row, "text")) == *text(row, "hash"));
	}
}

LAPILLI_TEST("バグ報告と仕様の下書きの中身が TS 版と同じ") {
	for (const auto& row : fixture().at("reports")) {
		auto actual = outcome([&] {
			const auto r = check_report(row.at("value"), {"LUDIARS/cookieclicker"});
			Json logs = Json::array();
			std::vector<LogLink> links;
			for (const auto& log : r.logs) {
				logs.push_back(Json{{"name", log.name}, {"base64", lapilli::crypto::base64_encode(log.content)}});
				links.push_back({log.name, "https://cdn/" + log.name});
			}
			return Json{{"title", r.title}, {"repo", r.repo}, {"labels", r.labels}, {"logs", logs}, {"body", issue_body(r, "ね|こ", "5", links)}};
		});
		if (actual.contains("value")) actual = Json(actual.at("value"));
		actual["value"] = row.at("value");
		LAPILLI_CHECK(same(actual, row, "report"));
	}
	const std::vector<SpecRepo> repos = {{"LUDIARS/CookieClicker", "CookieClicker", "pf-1"}};
	std::optional<PullRequest> sample;
	for (const auto& row : fixture().at("pull_requests")) {
		const auto pr = pull_request_for_draft(*text(row, "repo"), row.at("payload"), repos);
		if (!sample) sample = pr;
		LAPILLI_CHECK(pr.has_value() == !row.at("event").is_null());
		if (!pr || row.at("event").is_null()) continue;
		LAPILLI_CHECK(same(Json{{"repo", pr->repo}, {"number", pr->number}, {"headSha", pr->head_sha}, {"title", pr->title}, {"url", pr->url}, {"draft", pr->draft}},
			row.at("event"), "pull request"));
		LAPILLI_CHECK(spec_event_id(*pr) == *text(row, "event_id"));
		LAPILLI_CHECK(spec_fragment(*pr, "diff --git a b\n+あ") == *text(row, "fragment"));
	}
	std::string diff;
	for (int i = 0; i < 100050; ++i) diff += "あ";
	const auto cut = spec_fragment(*sample, diff);
	const auto length = lapilli::text::js_length(cut);
	LAPILLI_CHECK(length == fixture().at("long_fragment").at("length").get<std::size_t>());
	LAPILLI_CHECK(lapilli::text::js_slice(cut, static_cast<long long>(length) - 60) == *text(fixture().at("long_fragment"), "tail"));
	for (const auto& row : fixture().at("comments")) LAPILLI_CHECK(spec_comment(text(row, "link"), row.at("prepared").get<bool>()) == *text(row, "text"));
}

LAPILLI_TEST("設定の読み方が TS 版と同じ") {
	for (const auto& row : fixture().at("config")) {
		config::MapEnv env;
		for (const auto& [name, value] : row.at("env").items()) env.set(name, value.get<std::string>());
		Json actual{{"section", row.at("section")}, {"env", row.at("env")}};
		try {
			actual["value"] = config_json(resolve_config(row.at("section"), env, "/work"));
		} catch (const std::invalid_argument&) {
			actual["throws"] = true;
		}
		LAPILLI_CHECK(same(actual, row, "config"));
	}
}

LAPILLI_TEST("つないでから切れるまでと上流への問い合わせが TS 版と同じ") {
	Bench bench;
	{
		auto db = lapilli::sqlite::Database::open(bench.path);
		org::Store reader(std::move(db), {"notnull", "pk"});
		for (const auto& [table, columns] : fixture().at("tables").items()) {
			auto rows = reader.read([&](org::Tx& tx) { return tx.query("SELECT name, type, \"notnull\", dflt_value, pk FROM pragma_table_info('" + table + "')"); });
			LAPILLI_CHECK(same(rows, columns, "table " + table));
		}
	}
	std::size_t index = 0;
	for (const auto& step : fixture().at("steps")) {
		auto actual = bench.run(step);
		actual["asked"] = bench.world.asked;
		Json expected = Json::object();
		for (const auto& [key, value] : actual.items()) expected[key] = step.at(key);
		LAPILLI_CHECK(same(actual, expected, "step " + std::to_string(index++) + " " + step.dump().substr(0, 160)));
	}
	LAPILLI_CHECK(same(bench.dump(), fixture().at("dump"), "dump"));
	for (const auto& [user, rows] : fixture().at("exported").items()) LAPILLI_CHECK(same(bench.store->export_person(user), rows, "export"));
	const auto& erased = fixture().at("erased");
	LAPILLI_CHECK(same(bench.store->erase_person(*text(erased, "user")), erased.at("counts"), "erase"));
	LAPILLI_CHECK(same(bench.dump(), erased.at("dump"), "erased dump"));
	std::size_t at = 0;
	for (const auto& row : fixture().at("cleanup")) {
		const auto& step = HubStore::cleanup_steps().at(at++ % HubStore::cleanup_steps().size());
		LAPILLI_CHECK(step.name == *text(row, "name") && step.days == row.at("days").get<std::int64_t>());
		LAPILLI_CHECK(bench.store->clean(step, row.at("cutoff").get<std::int64_t>(), 3) == row.at("changed").get<std::int64_t>());
	}
	LAPILLI_CHECK(same(bench.dump(), fixture().at("cleaned"), "cleaned dump"));
}

LAPILLI_TEST("カリオペは保存済みの文書だけを返し、作り直しは載せない") {
	Bench bench;
	const Identity who{{}, {"1", "x", ""}};
	const auto call = [&](const char* method, const Json& payload) {
		return outcome([&] { return bench.methods.call(who, [](const std::string&, bool) {}, method, payload); });
	};
	LAPILLI_CHECK(call("calliope.product", Json{{"project", "CookieClicker"}}).at("code") == "not_found");
	LAPILLI_CHECK(call("calliope.refresh", Json{{"project", "CookieClicker"}}).at("code") == "upstream_unavailable");
	LAPILLI_CHECK(call("calliope.refresh", Json{{"project", "Nope"}}).at("code") == "not_found");
	const auto capabilities = call("hub.capabilities", Json::object()).at("value");
	LAPILLI_CHECK(capabilities.at("methods").size() + 1 == method_names().size());
	LAPILLI_CHECK(same(capabilities.at("breviariumProjects"), Json::array({"cc", "Second", "Unbound"}), "projects"));
	LAPILLI_CHECK(same(capabilities.at("notionBoards").front(), Json{{"id", "tasks"}, {"name", "タスク"}}, "boards"));
}

LAPILLI_TEST("Discord に確かめられないときは待たせずに閉じる") {
	Bench bench;
	bench.run(Json{{"op", "token"}, {"who", "alice"}, {"sub", "issue"}});
	const auto token = "glu_" + lapilli::crypto::base64url_encode(std::string(32, '\x01'));
	const auto seen = bench.run(Json{{"op", "open"}, {"name", "a"}, {"authorization", "Bearer " + token}, {"discord_down", true}});
	LAPILLI_CHECK(seen.at("state").at("a").at("closed").at("code") == kCloseTryAgainLater);
	LAPILLI_CHECK(bench.registry.size() == 0);
}
