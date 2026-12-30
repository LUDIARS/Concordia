// Domain: ana-engine
// Only compiled for the explicitly configured isolated test target.
// Thread-safety: thread-safe。env は mutex で守る
#pragma once
#include <fixtures.hpp>
#include <lapilli/http/server.hpp>
#include <mutex>
#include "ana/progress_fixture.hpp"
#include <lapilli/crypto.hpp>
#include "ana/surface_bench.hpp"
#include "ana/gate_fixture.hpp"

namespace concordia::ana::test {
struct Directory {
	GateFixture gates;
	std::mutex mutex;
	std::shared_ptr<programs::Environment> env = std::make_shared<programs::Environment>(programs::samples([](const std::string& v) {return lapilli::crypto::sha256_hex(v);}));
	lapilli::http::ServerResponse serve(const lapilli::http::ServerRequest& req, surface::Runtime& runtime) {
		using lapilli::http::ServerResponse;
		if (req.header("x-concordia-admin-token")!="test-token" || req.header("sec-fetch-site")!="same-origin")
			return ServerResponse::json(403,"{}");
		const auto required=gates.views(runtime);
		std::lock_guard guard(mutex);
		if (req.method=="POST") {
			if (req.body.size()>1024 || req.header("content-type")!="application/json") return ServerResponse::json(400,"{}");
			try {
				if (!programs::settings(env->workers,lapilli::json::parse_strict(req.body))) return ServerResponse::json(409,"{}");
			} catch (const std::exception&) {return ServerResponse::json(400,"{}");}
		} else if (req.method!="GET") return ServerResponse::json(405,"{}");
		auto snapshot=env->workers;
		snapshot["now"]=env->now;
		snapshot["gates"]=required;
		snapshot["synthetic"]=true;
		snapshot["progress"]=progress::sample(req.path=="/v1/ana/test-program-workers/next"?1:0);
		auto res=ServerResponse::json(200,snapshot.dump());
		lapilli::http::set_header(res.headers,"cache-control","no-store");
		return res;
	}
};
inline void add_program_fixture(surface::RuntimeDeps& deps, Directory& directory) {
	auto provider = std::make_shared<SyntheticProvider>(lapilli::json::parse_strict(programs::catalog), std::make_shared<Books>(), [] {
		return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
	});
	std::weak_ptr<SyntheticProvider> weak = provider;
	provider->answer = [&directory, weak](const ExecuteRequest& request) -> std::optional<Result> {
		const auto owner = weak.lock();
		if (!owner) return {};
		std::lock_guard guard(directory.mutex);
		const auto reply = programs::invoke(*directory.env, request.target.pin.subject, request.args, request.approval_id.has_value());
		if (!reply) return owner->failed(request, "refused");
		return owner->succeeded(request, reply->outcome, reply->output);
	};
	std::set<std::string> subjects;
	for (const auto& [id, entry] : programs::registry().items()) subjects.insert(id);
	deps.providers.push_back({"nodes", provider, subjects, {"p1"}, false, false});
}
}
