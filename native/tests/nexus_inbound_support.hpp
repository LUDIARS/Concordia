// Domain: nexus-intake
// 各自の Nexus から受ける口のテスト (nexus_hook_log・nexus_work・nexus_proposals) で使う道具: 名乗り・見る人・要求の作り方。
#pragma once
#include "federation/sites_repo.hpp"
#include "http/access.hpp"
#include "settings_support.hpp"

#include <lapilli/http/server.hpp>

#include <map>
#include <string>
#include <utility>

namespace concordia::test {

//拠点 site-a (持ち主 user-a)・site-b (user-b)・site-c (対応なし)
struct InboundSites {
	std::int64_t now;
	TempDb files;
	federation::SitesRepo sites{files.open(), box(), [this] { return now / 1000; }};
	std::map<std::string, std::string> owners = {{"site-a", "user-a"}, {"site-b", "user-b"}};
	std::map<std::string, std::string> tokens;

	explicit InboundSites(std::int64_t at) : now(at) {
		for (const char* id : {"site-a", "site-b", "site-c"}) tokens[id] = *sites.create(id, std::string("PC ") + id);
	}
	lapilli::http::ServerRequest signed_request(const std::string& site, const std::string& method, const std::string& target, std::string body = {}) const {
		auto out = request(method, target, std::move(body));
		out.headers.emplace_back("x-concordia-site-id", site);
		out.headers.emplace_back("authorization", "Bearer " + tokens.at(site));
		return out;
	}
	static lapilli::http::ServerRequest request(const std::string& method, const std::string& target, std::string body = {}) {
		lapilli::http::ServerRequest out;
		out.method = method;
		out.path = target.substr(0, target.find('?'));
		if (const auto mark = target.find('?'); mark != std::string::npos) out.query = target.substr(mark + 1);
		out.body = std::move(body);
		out.remote_address = "127.0.0.1";
		return out;
	}
	static http::RequestContext admin() {
		http::RequestContext context;
		context.viewer.is_admin = true;
		context.admin_actor = web_sso::AdminActor::Allowed;
		return context;
	}
	static http::RequestContext user(const std::string& id) {
		http::RequestContext context;
		context.viewer.user_id = id;
		return context;
	}
};

struct Answer {
	int status = 0;
	Json body;
	[[nodiscard]] std::string error() const { return body.value("error", std::string()); }
	[[nodiscard]] std::string detail() const { return body.value("detail", std::string()); }
};
template <class Response>
Answer answer_of(const Response& response) { return {response->status, Json::parse(response->body)}; }

} // namespace concordia::test
