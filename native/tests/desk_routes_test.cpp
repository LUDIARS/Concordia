// Domain: request-desk
// P7h: /v1/desk の口と PATCH /v1/control/cards/:id (管制カードの人の捌き)。
// 期待値は TS 版 (src/api/desk.ts・api/control-cards.ts・control-cards/service.ts) を native/parity/tools/desk.mjs で
// 動かして書き出したもの (native/parity/fixtures/desk.json の routes・card_patch)。状態・error・応答の本体を突き合わせる。
// zod の検査で断る 400 の detail は fixture では空 (zod-lite は文言を作れない) なので、ここに書いた文言は
// 本物の zod v3 (3.25) で確かめたもの。依頼者の扱い・見えないカード・止めているときの 503 は C++ 版だけのテスト
#include "control_cards/repository.hpp"
#include "control_cards/schema.hpp"
#include "desk/service.hpp"
#include "http/desk_routes.hpp"
#include "http/routes.hpp"
#include "support/test_paths.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>

#ifdef _WIN32
#include "support/msvc/posix_shim.hpp"
#else
#include <stdlib.h>
#endif

using namespace concordia;
using namespace concordia::desk;
using lapilli::json::Json;
using lapilli::sqlite::Database;

namespace {

const Json& fixture() {
	static const Json loaded = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/desk.json", std::ios::binary);
		std::stringstream text;
		text << in.rdbuf();
		return lapilli::json::parse(text.str());
	}();
	return loaded;
}

bool same(const Json& actual, const Json& expected, const std::string& what = {}) {
	const auto a = nlohmann::json::parse(actual.dump());
	const auto e = nlohmann::json::parse(expected.dump());
	if (a == e) return true;
	std::cerr << "mismatch " << what << "\n  actual:   " << a.dump() << "\n  expected: " << e.dump() << "\n";
	return false;
}

struct TempDb {
	std::string dir;
	std::string path;
	TempDb() {
		char pattern[] = "/tmp/concordia-p7h-routes-XXXXXX";
		dir = mkdtemp(pattern);
		path = dir + "/cc.db";
	}
	~TempDb() { std::filesystem::remove_all(dir); }
	Database open() const {
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		return Database::open(path, options);
	}
};

lapilli::http::ServerRequest request(const std::string& method, const std::string& target, const std::string& body = {}) {
	lapilli::http::ServerRequest r;
	r.method = method;
	r.target = target;
	const auto q = target.find('?');
	r.path = target.substr(0, q);
	r.query = q == std::string::npos ? std::string() : target.substr(q + 1);
	r.body = body;
	r.remote_address = "127.0.0.1";
	return r;
}

std::vector<DeskProject> fixture_projects() {
	std::vector<DeskProject> out;
	for (const auto& p : fixture().at("routing").at("projects")) {
		out.push_back({p.at("code").get<std::string>(), p.at("name").get<std::string>(), p.at("repoPath").get<std::string>()});
	}
	return out;
}

Json body_of(const lapilli::http::ServerResponse& response) { return lapilli::json::parse(response.body); }

std::optional<std::string> header(const lapilli::http::ServerResponse& response, const std::string& name) {
	for (const auto& [key, value] : response.headers) {
		if (key == name) return value;
	}
	return std::nullopt;
}

//fixture の body (オブジェクトか、そのまま送る文字列)
std::string wire(const Json& body) {
	if (body.is_null()) return {};
	if (body.is_string()) return body.get<std::string>();
	return body.dump();
}

struct DeskRig {
	TempDb temp;
	std::unique_ptr<DeskRepository> repo;
	std::unique_ptr<control_cards::ControlCardRepository> cards;
	std::unique_ptr<DeskService> service;
	std::int64_t now = 2000;
	int seq = 0;
	bool enabled = true;
	std::map<std::string, std::string> holders;
	std::vector<std::string> changed;

	DeskRig() {
		{
			auto db = temp.open();
			ensure_desk_schema(db);
			control_cards::ensure_schema(db);
		}
		repo = std::make_unique<DeskRepository>(temp.open());
		cards = std::make_unique<control_cards::ControlCardRepository>(temp.open());
		service = std::make_unique<DeskService>(*repo, DeskServicePorts{[this] { return now; }, [this] { return "req-" + std::to_string(++seq); },
														   [this] { return enabled; }, [] { return fixture_projects(); },
														   [this](const std::string& task) -> std::optional<std::string> {
															   const auto it = holders.find(task);
															   if (it == holders.end()) return std::nullopt;
															   return it->second;
														   }});
	}

	http::DeskRouteDeps deps() {
		http::DeskRouteDeps d;
		d.service = service.get();
		d.cards = cards.get();
		d.mode = config::ModeDecision{config::Mode::solo, std::string("owner-1")};
		d.on_change = [this](const DeskRequest& r) { changed.push_back(r.id); };
		d.now_ms = [this] { return now; };
		return d;
	}

	lapilli::http::ServerResponse call(const lapilli::http::ServerRequest& r, const http::RequestContext& context = {}) {
		const auto response = http::handle_desk(deps(), r, context);
		if (!response) throw std::runtime_error("no response for " + r.target);
		return *response;
	}
};

//fixture の zod の 400 (detail が空) に代わる、本物の zod v3 の文言
const std::map<std::size_t, std::vector<std::string>>& route_details() {
	static const std::map<std::size_t, std::vector<std::string>> details{
		{5, {"client_request_id か request_key のどちらか 1 つ"}},
		{7, {"client_request_id か request_key のどちらか 1 つ"}},
		{8, {"Unrecognized key(s) in object: 'extra'"}},
		{9, {"Invalid enum value. Expected 'claude' | 'codex', received 'gpt'"}},
		{10, {"String must contain at least 1 character(s)"}},
		{11, {"Expected object, received null"}},
		{15, {"String must contain at least 1 character(s)"}},
	};
	return details;
}

const std::map<std::size_t, std::vector<std::string>>& patch_details() {
	static const std::map<std::size_t, std::vector<std::string>> details{
		{1, {"Unrecognized key(s) in object: 'state'"}},
		{9, {"Invalid datetime"}},
		{10, {"Invalid enum value. Expected 'high' | 'normal' | 'low', received 'urgent'"}},
		{11, {"String must contain at most 100 character(s)"}},
		{12, {"Expected boolean, received string"}},
		{13, {"Expected object, received null"}},
	};
	return details;
}

bool same_response(const Json& actual, Json expected, const std::map<std::size_t, std::vector<std::string>>& details, std::size_t index,
	const std::string& what) {
	if (expected.is_object() && expected.contains("detail") && expected.at("detail").is_array() && expected.at("detail").empty()) {
		const auto it = details.find(index);
		if (it == details.end()) {
			std::cerr << "no zod detail for " << what << "\n";
			return false;
		}
		expected["detail"] = it->second;
	}
	return same(actual, expected, what);
}

control_cards::CardSourceItem item(const std::string& kind, const std::string& key, control_cards::CardKind card_kind, const std::string& summary,
	std::optional<std::string> session, std::optional<std::string> project, std::optional<std::string> link) {
	control_cards::CardSourceItem i;
	i.source_kind = kind;
	i.source_key = key;
	i.card_kind = card_kind;
	i.summary = summary;
	i.raised_at = 1;
	i.session_id = std::move(session);
	i.project = std::move(project);
	i.link = std::move(link);
	return i;
}

} // namespace

LAPILLI_TEST("/v1/desk の口は TS 版と同じ (台本)") {
	DeskRig rig;
	std::size_t index = 0;
	for (const auto& step : fixture().at("routes")) {
		const auto i = index++;
		const auto what = "route step " + std::to_string(i) + " " + step.at("method").get<std::string>() + " " + step.at("target").get<std::string>();
		rig.enabled = step.at("enabled").get<bool>();
		//fixture の途中で依頼の状態を作る (desk.mjs と同じ操作)
		if (i == 24) {
			const auto current = *rig.repo->find("req-1");
			DeskRequestPatch patch;
			patch.routing_issue = std::optional<std::string>("project");
			patch.error = std::optional<std::string>("依頼の対象プロジェクトを選ぶ");
			rig.repo->transition(current, patch, rig.now);
			auto card = item("desk-project-selection", "desk:req-1", control_cards::CardKind::human_judgment, "依頼の対象プロジェクトを選ぶ",
				std::nullopt, std::nullopt, std::string("/desk?request=req-1"));
			card.raised_at = 2000;
			rig.cards->open("card-p1", card, rig.now);
		}
		if (i == 32) {
			auto current = *rig.repo->find("req-1");
			DeskRequestPatch launching;
			launching.state = DeskState::launching;
			launching.spawn_id = std::optional<std::string>("task-1");
			launching.routing_issue = std::optional<std::string>();
			current = *rig.repo->transition(current, launching, rig.now);
			DeskRequestPatch failed;
			failed.state = DeskState::launch_failed;
			failed.routing_issue = std::optional<std::string>("launch");
			failed.error = std::optional<std::string>("失敗");
			rig.repo->transition(current, failed, rig.now);
		}
		const auto target = "/v1/desk" + step.at("target").get<std::string>();
		//C++ 版の積み直しは管理トークンが要る (TS 版は誰でも押せた)
		http::RequestContext context;
		if (target.ends_with("/retry-launch")) context.admin_actor = web_sso::AdminActor::Allowed;
		const auto response = rig.call(request(step.at("method").get<std::string>(), target, wire(step.at("body"))), context);
		LAPILLI_CHECK_EQ(response.status, step.at("status").get<int>());
		auto expected = step.at("response");
		//C++ 版の積み直しは台帳のタスク ID (spawn_id) を空にする (決定 44)
		if ((i == 32 || i == 38) && expected.is_object()) expected["request"]["spawn_id"] = nullptr;
		LAPILLI_CHECK(same_response(body_of(response), expected, route_details(), i, what));
		LAPILLI_CHECK(header(response, "cache-control") == std::optional<std::string>("no-store"));
		rig.now += 10;
	}
	//受け付けた依頼と人の操作で変わった依頼を知らせる (カードの同期・スレッド)
	const std::vector<std::string> changed{"req-1", "req-2", "req-3", "req-1", "req-1"};
	LAPILLI_CHECK(rig.changed == changed);
}

LAPILLI_TEST("PATCH /v1/control/cards/:id は TS 版と同じ (台本)") {
	TempDb temp;
	{
		auto db = temp.open();
		control_cards::ensure_schema(db);
	}
	control_cards::ControlCardRepository cards(temp.open());
	using K = control_cards::CardKind;
	const auto& fx = fixture().at("card_patch");
	const std::vector<std::pair<std::string, control_cards::CardSourceItem>> opened{
		{"ask-1", item("ask-card", "ask-card:1", K::human_judgment, "質問", std::string("s1"), std::string("Cc"), std::string("/sessions/s1"))},
		{"card-1", item("human-command", "7:0", K::human_action, "gh auth login", std::string("s1"), std::string("Cc"), std::string("/sessions/s1"))},
		{"kz-1", item("kaizen-proposal", "kaizen:1", K::human_judgment, "改善", std::nullopt, std::nullopt, std::nullopt)},
		{"desk-1", item("desk-routing-issue", "desk:r1", K::human_action, "確かめる", std::nullopt, std::string("Cc"), std::string("/desk?request=r1"))},
	};
	const auto strip = [](Json card) {
		card.erase("owner_user_id");
		return card;
	};
	for (auto [id, source] : opened) {
		if (id == "card-1") source.human_action = "`gh auth login`";
		const auto card = cards.open(id, source, 1);
		LAPILLI_CHECK(same(strip(http::card_json(card)), fx.at("opened").at(id), "opened " + id));
	}
	http::DeskRouteDeps deps;
	deps.cards = &cards;
	deps.now_ms = [] { return std::int64_t{5}; };
	std::size_t index = 0;
	for (const auto& step : fx.at("steps")) {
		const auto i = index++;
		const auto what = "patch step " + std::to_string(i) + " " + step.at("id").get<std::string>();
		const auto response = http::handle_desk(deps, request("PATCH", "/v1/control/cards/" + step.at("id").get<std::string>(), wire(step.at("body"))), {});
		LAPILLI_CHECK(response.has_value());
		LAPILLI_CHECK_EQ(response->status, step.at("status").get<int>());
		auto actual = body_of(*response);
		if (actual.contains("card")) actual["card"] = strip(actual["card"]);
		LAPILLI_CHECK(same_response(actual, step.at("response"), patch_details(), i, what));
	}
}

LAPILLI_TEST("持ち主からの依頼の見分け") {
	DeskRig rig;
	const auto submit = [&](const std::string& id, const http::RequestContext& context, const std::map<std::string, std::string>& headers) {
		auto r = request("POST", "/v1/desk/requests", Json{{"client_request_id", id}, {"body", "依頼"}}.dump());
		for (const auto& [k, v] : headers) lapilli::http::set_header(r.headers, k, v);
		const auto response = rig.call(r, context);
		LAPILLI_CHECK_EQ(response.status, 202);
		return rig.repo->find_by_key("web:" + id)->requester_trusted;
	};
	const std::map<std::string, std::string> same_origin{{"host", "cc.example.com"}, {"origin", "https://cc.example.com"}, {"sec-fetch-site", "same-origin"}};
	//トークン無しの loopback は外からの依頼
	LAPILLI_CHECK(!submit("abcdefgh-1", {}, {}));
	//管理トークン
	http::RequestContext admin;
	admin.admin_actor = web_sso::AdminActor::Allowed;
	LAPILLI_CHECK(submit("abcdefgh-2", admin, {}));
	//持ち主の SSO は同じオリジンの画面からだけ
	http::RequestContext owner;
	owner.web_identity = web_sso::EnterpriseSession{"owner-1", "p", "org", "member", 0};
	LAPILLI_CHECK(submit("abcdefgh-3", owner, same_origin));
	LAPILLI_CHECK(!submit("abcdefgh-4", owner, {}));
	//持ち主でない SSO
	http::RequestContext other;
	other.web_identity = web_sso::EnterpriseSession{"user-2", "p", "org", "admin", 0};
	LAPILLI_CHECK(!submit("abcdefgh-5", other, same_origin));
	//org は管理の役割の人
	const config::ModeDecision org{config::Mode::org, std::nullopt};
	const auto with = [&](const std::map<std::string, std::string>& headers) {
		auto r = request("POST", "/v1/desk/requests");
		for (const auto& [k, v] : headers) lapilli::http::set_header(r.headers, k, v);
		return r;
	};
	LAPILLI_CHECK(http::desk_requester_trusted(org, with(same_origin), other));
	LAPILLI_CHECK(!http::desk_requester_trusted(org, with(same_origin), owner));
}

LAPILLI_TEST("止めているときの 503・claim・見えないカード") {
	DeskRig rig;
	rig.call(request("POST", "/v1/desk/requests", R"({"client_request_id":"abcdefgh-1","body":"依頼"})"));
	rig.enabled = false;
	//止めているとき: 人の操作の口は 503、読む口は答える
	LAPILLI_CHECK_EQ(rig.call(request("POST", "/v1/desk/requests/req-1/project", R"({"project":"cc"})")).status, 503);
	http::RequestContext manager;
	manager.admin_actor = web_sso::AdminActor::Allowed;
	LAPILLI_CHECK_EQ(rig.call(request("POST", "/v1/desk/requests/req-1/retry-launch"), manager).status, 503);
	http::RequestContext tokenless;
	tokenless.admin_actor = web_sso::AdminActor::Missing;
	LAPILLI_CHECK_EQ(rig.call(request("POST", "/v1/desk/requests/req-1/retry-launch"), tokenless).status, 401);
	manager.client = "tool-1";
	LAPILLI_CHECK_EQ(rig.call(request("POST", "/v1/desk/requests/req-1/retry-launch"), manager).status, 403);
	LAPILLI_CHECK_EQ(rig.call(request("POST", "/v1/desk/requests/req-1/claim", R"({"session_id":"runner-1"})")).status, 503);
	//形の誤りは止めていても 400
	LAPILLI_CHECK_EQ(rig.call(request("POST", "/v1/desk/requests/req-1/claim", R"({"session_id":""})")).status, 400);
	LAPILLI_CHECK_EQ(rig.call(request("GET", "/v1/desk/requests/req-1")).status, 200);
	LAPILLI_CHECK_EQ(rig.call(request("GET", "/v1/desk/requests")).status, 200);
	LAPILLI_CHECK_EQ(rig.call(request("DELETE", "/v1/desk/requests")).status, 405);
	LAPILLI_CHECK_EQ(rig.call(request("POST", "/v1/desk/requests/req-1/other")).status, 404);
	//台帳の貸出の持ち主と照らす claim
	rig.enabled = true;
	auto current = *rig.repo->find("req-1");
	DeskRequestPatch launching;
	launching.state = DeskState::launching;
	launching.spawn_id = std::optional<std::string>("task-7");
	launching.task_reference = std::optional<std::string>("actio:t7");
	current = *rig.repo->transition(current, launching, rig.now);
	DeskRequestPatch running;
	running.state = DeskState::running;
	rig.repo->transition(current, running, rig.now);
	rig.holders["task-7"] = "runner-1";
	LAPILLI_CHECK_EQ(rig.call(request("POST", "/v1/desk/requests/req-1/claim", R"({"session_id":"runner-2"})")).status, 409);
	const auto claimed = rig.call(request("POST", "/v1/desk/requests/req-1/claim", R"({"session_id":" runner-1 "})"));
	LAPILLI_CHECK_EQ(claimed.status, 200);
	LAPILLI_CHECK(same(body_of(claimed), Json{{"task_reference", "actio:t7"}}, "claim"));
	//持ち主の付いたカードは見えない人には無いのと同じ
	auto owned = item("ask-card", "ask-card:9", control_cards::CardKind::human_judgment, "質問", std::nullopt, std::nullopt, std::nullopt);
	owned.owner_user_id = "owner-1";
	rig.cards->open("own-1", owned, 1);
	http::RequestContext stranger;
	stranger.viewer.user_id = "user-2";
	LAPILLI_CHECK_EQ(rig.call(request("PATCH", "/v1/control/cards/own-1", R"({"priority":"low"})"), stranger).status, 404);
	http::RequestContext holder;
	holder.viewer.user_id = "owner-1";
	const auto triaged = rig.call(request("PATCH", "/v1/control/cards/own-1", R"({"priority":"low","actor":"neco"})"), holder);
	LAPILLI_CHECK_EQ(triaged.status, 200);
	LAPILLI_CHECK(body_of(triaged).at("card").at("triaged_by") == "human:neco");
	//desk_routes_need_lane
	LAPILLI_CHECK(http::desk_routes_need_lane(request("GET", "/v1/desk/requests")));
	LAPILLI_CHECK(http::desk_routes_need_lane(request("PATCH", "/v1/control/cards/x")));
	LAPILLI_CHECK(!http::desk_routes_need_lane(request("GET", "/v1/control/cards/x")));
}
