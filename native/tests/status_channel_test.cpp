// Domain: service-status
// サービスの稼働のチャンネル (TS 版 render.test.ts / publisher.test.ts の写しと、Discord の REST の口)
#include "notify/discord_config.hpp"
#include "notify/discord_rest.hpp"
#include "notify/status_channel.hpp"
#include "service_status/publisher.hpp"
#include "service_status/render.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>

#include <concepts>
#include <map>
#include <stdexcept>

using namespace concordia;
using namespace concordia::service_status;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using lapilli::json::Json;

namespace {

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

struct Post {
	std::string content;
	std::string nonce;
};

struct Fixture {
	std::map<std::string, std::string> store;
	std::map<std::string, Post> posts;
	int next_id = 0;
	int sends = 0;
	int edits = 0;
	std::vector<std::string> removed;
	std::function<void(const std::string&)> remove_hook;
	bool edit_gone = false;
	bool send_throws_after = false;
	bool send_throws_before = false;
	int nonces = 0;

	StatusStore status_store() {
		return StatusStore{
			[this](const std::string& key) -> std::optional<std::string> {
				const auto it = store.find(key);
				if (it == store.end()) return std::nullopt;
				return it->second;
			},
			[this](const std::string& key, const std::string& value) { store[key] = value; },
		};
	}
	StatusChannelPort port() {
		StatusChannelPort p;
		p.send = [this](const std::string& content, const std::string& nonce) {
			++sends;
			if (send_throws_before) throw std::runtime_error("timeout");
			const auto id = std::to_string(++next_id);
			posts[id] = {content, nonce};
			if (send_throws_after) throw std::runtime_error("connection lost");
			return id;
		};
		p.edit = [this](const std::string& id, const std::string& content) {
			++edits;
			if (edit_gone) return false;
			posts.at(id).content = content;
			return true;
		};
		p.remove = [this](const std::string& id) {
			if (remove_hook) remove_hook(id);
			removed.push_back(id);
			posts.erase(id);
		};
		p.find_nonce = [this](const std::string& nonce) -> std::optional<std::string> {
			for (const auto& [id, post] : posts) {
				if (post.nonce == nonce) return id;
			}
			return std::nullopt;
		};
		return p;
	}
	StatusPublisher publisher() {
		return StatusPublisher(status_store(), port(), [this] {
			auto text = std::to_string(++nonces);
			return std::string(24 - text.size(), '0') + text;
		});
	}
	Json ledger() { return lapilli::json::parse(store.at("service_status_ledger")); }
	void seed_history(const std::vector<std::string>& ids) {
		auto l = ledger();
		l["history"] = ids;
		store["service_status_ledger"] = lapilli::json::stringify(l);
		for (const auto& id : ids) posts[id] = {"legacy transition", "legacy"};
	}
};

StatusProjection projection(Health state = Health::up) {
	StatusService service;
	service.site_id = "self";
	service.code = "cc";
	service.name = "Concordia";
	service.project = "Cc";
	service.state = state;
	service.checked_at = 100;
	StatusProjection p;
	p.sites.push_back(StatusSite{"self", "HQ", true, true, false});
	p.services.push_back(service);
	if (state == Health::up) p.running.push_back(service);
	return p;
}

template <std::invocable F>
std::string thrown(F&& f) {
	try {
		f();
	} catch (const std::exception& error) {
		return error.what();
	}
	return {};
}

} // namespace

LAPILLI_TEST("稼働の表: 接続断の拠点を稼働とせず、名前のメンションやリンクは崩す (TS 版 render.test.ts)") {
	StatusProjection p;
	p.sites.push_back(StatusSite{"a", "@everyone\n<site>[link](https://invalid.example)", false, false, false});
	const auto pages = status_pages(p);
	LAPILLI_CHECK(contains(pages[0], "稼働中: 0 サービス"));
	LAPILLI_CHECK(contains(pages[0], "接続断"));
	LAPILLI_CHECK(!contains(pages[0], "@everyone"));
	LAPILLI_CHECK(!contains(pages[0], "[link]("));
	LAPILLI_CHECK(contains(status_pages(std::nullopt)[0], "以前の稼働状態は未確認"));
}

LAPILLI_TEST("稼働の表: 消された投稿は作り直し、履歴は作らない") {
	Fixture f;
	auto publisher = f.publisher();
	publisher.refresh(projection(), "hq");
	f.posts.clear();
	f.edit_gone = true;
	publisher.refresh(projection(), "hq");
	LAPILLI_CHECK(f.posts.size() == 1u);
	LAPILLI_CHECK(f.sends == 2);
	LAPILLI_CHECK(f.ledger()["history"].empty());
}

LAPILLI_TEST("稼働の表: 稼働と停止の行き来と再起動では書き換えるだけ") {
	Fixture f;
	auto publisher = f.publisher();
	publisher.refresh(projection(), "hq");
	publisher.refresh(projection(Health::down), "hq");
	f.publisher().refresh(projection(), "hq");
	LAPILLI_CHECK(f.posts.size() == 1u);
	LAPILLI_CHECK(f.sends == 1);
	LAPILLI_CHECK(contains(f.posts.begin()->second.content, "Concordia"));
	LAPILLI_CHECK(f.ledger()["history"].empty());
}

LAPILLI_TEST("稼働の表: 見せる範囲が変わっても新しい投稿はせず、その場で書き換える") {
	Fixture f;
	auto publisher = f.publisher();
	publisher.refresh(projection(), "all");
	f.seed_history({"90", "91"});
	publisher.refresh(StatusProjection{}, "none");
	LAPILLI_CHECK(f.removed.size() == 2u);
	LAPILLI_CHECK(f.sends == 1);
	LAPILLI_CHECK(f.posts.size() == 1u);
	LAPILLI_CHECK(!contains(f.posts.begin()->second.content, "Concordia"));
}

LAPILLI_TEST("稼働の表: 観測が読めないときも古い履歴は消し、未確認と書き換える") {
	Fixture f;
	auto publisher = f.publisher();
	publisher.refresh(projection(), "hq");
	f.seed_history({"90", "91"});
	publisher.refresh(std::nullopt, "hq");
	LAPILLI_CHECK(f.posts.size() == 1u);
	LAPILLI_CHECK(f.sends == 1);
	LAPILLI_CHECK(f.ledger()["history"].empty());
	LAPILLI_CHECK(contains(f.posts.begin()->second.content, "以前の稼働状態は未確認"));
	//止めたら書き換えない
	publisher.refresh(projection(), "hq", [] { return true; });
	LAPILLI_CHECK(contains(f.posts.begin()->second.content, "以前の稼働状態は未確認"));
}

LAPILLI_TEST("稼働の表: 消せた分は先に覚え、途中で失敗しても次は残りから消す") {
	Fixture f;
	auto publisher = f.publisher();
	publisher.refresh(projection(), "hq");
	f.seed_history({"90", "91"});
	f.remove_hook = [](const std::string& id) {
		if (id == "91") throw std::runtime_error("forbidden");
	};
	LAPILLI_CHECK(thrown([&] { publisher.refresh(projection(), "hq"); }) == "forbidden");
	LAPILLI_CHECK(f.ledger()["history"] == Json::array({"91"}));
	f.remove_hook = nullptr;
	f.publisher().refresh(projection(), "hq");
	LAPILLI_CHECK(f.posts.size() == 1u);
	LAPILLI_CHECK(f.removed.size() == 2u);
}

LAPILLI_TEST("稼働の表: 届いたのに応答が失われた送信は nonce で探して戻し、送り直さない") {
	Fixture f;
	f.send_throws_after = true;
	LAPILLI_CHECK(thrown([&] { f.publisher().refresh(projection(), "hq"); }) == "connection lost");
	f.send_throws_after = false;
	f.publisher().refresh(projection(), "hq");
	LAPILLI_CHECK(f.posts.size() == 1u);
	LAPILLI_CHECK(f.sends == 1);
}

LAPILLI_TEST("稼働の表: 届いたか分からない送信は自動で送り直さず、手で直すまで止まる") {
	Fixture f;
	f.send_throws_before = true;
	auto publisher = f.publisher();
	LAPILLI_CHECK(thrown([&] { publisher.refresh(projection(), "hq"); }) == "timeout");
	LAPILLI_CHECK(contains(thrown([&] { publisher.refresh(projection(), "hq"); }), "manual_reconciliation_required"));
	LAPILLI_CHECK(f.sends == 1);
}

LAPILLI_TEST("稼働の表: 形の違う台帳は ID を使う前に止まる") {
	Fixture f;
	f.store["service_status_ledger"] = R"({"pages":["not-an-id"],"history":[],"previous":null,"scope":"hq"})";
	LAPILLI_CHECK(thrown([&] { f.publisher().refresh(projection(), "hq"); }) == "invalid_service_status_ledger");
	LAPILLI_CHECK(f.edits == 0);
	LAPILLI_CHECK(f.removed.empty());
	f.store["service_status_ledger"] = R"({"pages":[],"history":[],"previous":null,"scope":"hq","extra":1})";
	LAPILLI_CHECK(thrown([&] { f.publisher().refresh(projection(), "hq"); }) == "invalid_service_status_ledger");
}

LAPILLI_TEST("稼働の表: 古い版の履歴の送信を探して消し、送り直さない") {
	Fixture f;
	f.publisher().refresh(projection(), "hq");
	const std::string nonce = "0123456789abcdef01234567";
	f.posts["90"] = {"old transition", nonce};
	f.store["service_status_pending"] = R"({"nonce":"0123456789abcdef01234567","kind":"history","index":0,"previous":[]})";
	f.publisher().refresh(projection(Health::down), "hq");
	LAPILLI_CHECK(f.posts.size() == 1u);
	LAPILLI_CHECK(f.sends == 1);
	LAPILLI_CHECK(f.removed == std::vector<std::string>{"90"});
	LAPILLI_CHECK(f.store["service_status_pending"].empty());
}

LAPILLI_TEST("稼働の表: 多くても全部のサービスをページに分けて出し、最後を切らない") {
	Fixture f;
	auto data = projection();
	data.services.clear();
	for (int i = 0; i < 200; ++i) {
		auto service = projection().services[0];
		service.code = "service-" + std::to_string(i);
		service.name = "Service " + std::to_string(i);
		data.services.push_back(service);
	}
	data.running = data.services;
	f.publisher().refresh(data, "hq");
	LAPILLI_CHECK(f.posts.size() > 1u);
	bool last = false;
	for (const auto& [id, post] : f.posts) {
		LAPILLI_CHECK(lapilli::text::js_length(post.content) <= kStatusPageMaxLength);
		if (contains(post.content, "service-199")) last = true;
	}
	LAPILLI_CHECK(last);
}

LAPILLI_TEST("稼働の表の範囲: 本社は選び分けが無く、拠点とサービスを並べて記録する") {
	LAPILLI_CHECK(notify::status_scope(std::nullopt) == R"({"policy":1,"selection":null,"sites":null,"visible":null})");
	LAPILLI_CHECK(notify::status_scope(projection()) == R"({"policy":1,"selection":null,"sites":["self/HQ"],"visible":["self/cc"]})");
}

LAPILLI_TEST("稼働の表: 観測が読めないときは前の範囲の記録を使い、記録を書き換えない") {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	auto db = lapilli::sqlite::Database::open(":memory:", options);
	notify::ensure_discord_config_schema(db);
	notify::DiscordConfigRepository config(std::move(db));
	Fixture f;
	StatusPublisher publisher(notify::discord_status_store(config), f.port(), [] { return std::string(24, 'a'); });
	std::vector<std::string> warnings;
	bool fail = false;
	StatusSnapshot snapshot;
	snapshot.generated_at = 1000;
	snapshot.stale_after_ms = 60000;
	snapshot.sites.push_back(StatusSite{"self", "HQ", true, true, false});
	const auto store = notify::discord_status_store(config);
	notify::StatusChannelPorts ports{
		[&]() -> StatusSnapshot {
			if (fail) throw std::runtime_error("down");
			return snapshot;
		},
		publisher, store, [] { return 1000.0; }, [&](const std::string& m) { warnings.push_back(m); }};
	notify::refresh_status_channel(ports);
	const auto scope = config.get("service_status_effective_scope");
	LAPILLI_CHECK(scope.has_value());
	fail = true;
	notify::refresh_status_channel(ports);
	LAPILLI_CHECK(config.get("service_status_effective_scope") == scope);
	LAPILLI_CHECK(lapilli::json::parse(*config.get("service_status_ledger"))["scope"] == *scope);
	LAPILLI_CHECK(warnings == std::vector<std::string>{"service status observations unavailable"});
	LAPILLI_CHECK(contains(f.posts.begin()->second.content, "以前の稼働状態は未確認"));
}

LAPILLI_TEST("Discord の口: 通知を鳴らさない送信・消えた投稿の書き換え・消えた投稿の削除") {
	std::vector<ClientRequest> requests;
	std::vector<ClientResponse> answers;
	const auto fetch = [&](const ClientRequest& r) {
		requests.push_back(r);
		auto a = answers.front();
		answers.erase(answers.begin());
		return a;
	};
	notify::DiscordRest rest(notify::DiscordRestConfig{.api_base = "https://discord.test/api/v10", .token = "tok"}, fetch, [](auto) {});
	const std::string channel = "234567890123456789";
	ClientResponse created;
	created.status = 200;
	created.body = R"({"id":"345678901234567890"})";
	answers.push_back(created);
	const auto sent = rest.send_quiet(channel, "## サービス稼働", "000000000000000000000001");
	LAPILLI_CHECK(sent.ok && sent.id == std::optional<std::string>("345678901234567890"));
	const auto body = lapilli::json::parse(requests.back().body);
	LAPILLI_CHECK(body["flags"] == 4096);
	LAPILLI_CHECK(body["enforce_nonce"] == true);
	LAPILLI_CHECK(body["nonce"] == "000000000000000000000001");
	LAPILLI_CHECK(body["allowed_mentions"]["parse"] == Json::array());
	ClientResponse gone;
	gone.status = 404;
	gone.body = R"({"message":"Unknown Message","code":10008})";
	answers.push_back(gone);
	LAPILLI_CHECK(rest.edit_message(channel, "345678901234567890", "x").outcome == notify::DiscordEditOutcome::gone);
	LAPILLI_CHECK(requests.back().method == "PATCH");
	answers.push_back(gone);
	LAPILLI_CHECK(rest.delete_message(channel, "345678901234567890").ok);
	ClientResponse forbidden;
	forbidden.status = 403;
	forbidden.body = R"({"message":"Missing Access","code":50001})";
	answers.push_back(forbidden);
	LAPILLI_CHECK(rest.edit_message(channel, "345678901234567890", "x").outcome == notify::DiscordEditOutcome::failed);
	//nonce で探すのは Bot 自身の投稿だけ
	ClientResponse me;
	me.status = 200;
	me.body = R"({"id":"456789012345678901"})";
	ClientResponse list;
	list.status = 200;
	list.body = R"([{"id":"111111111111111111","author":{"id":"999999999999999999"},"nonce":"n1"},{"id":"222222222222222222","author":{"id":"456789012345678901"},"nonce":"n1"}])";
	answers.push_back(me);
	answers.push_back(list);
	const auto port = notify::discord_status_port(rest, channel);
	LAPILLI_CHECK(port.find_nonce("n1") == std::optional<std::string>("222222222222222222"));
	LAPILLI_CHECK(contains(requests.back().url, "/messages?limit=100"));
}
