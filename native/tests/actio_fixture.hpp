// Domain: taskflow
// Actio の口のテストの共通の道具: Node 版が書き出した期待値 (native/parity/fixtures/actio.json) の読み込みと、
// JSON の鍵の順を問わない比べ方、期待値の binding の読み方、本物の HTTP で答える偽の Actio。
#pragma once
#include "actio/binding.hpp"
#include "support/test_paths.hpp"

#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace actio_fixture {

using lapilli::Json;

inline const Json& fixture() {
	static const Json data = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/actio.json", std::ios::binary);
		const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		return lapilli::json::parse(text);
	}();
	return data;
}

//鍵の順を問わずに比べる。違えば両方を出す
inline bool same(const Json& actual, const Json& expected, const std::string& what = {}) {
	const auto a = nlohmann::json::parse(actual.dump());
	const auto e = nlohmann::json::parse(expected.dump());
	if (a == e) return true;
	std::cerr << "mismatch " << what << "\n  actual:   " << a.dump() << "\n  expected: " << e.dump() << "\n";
	return false;
}

//期待値の欄 (result / error など)。無い欄は "<missing>" を返す (アサートで落とさず、比べた側で食い違いとして出る)。
//引数の評価順で、例外を投げる側より先に読まれることがあるので、ここでは何も出さない
inline const Json& want(const Json& scenario, const char* key) {
	static const Json missing = "<missing>";
	const auto found = scenario.find(key);
	return found != scenario.end() ? *found : missing;
}

inline std::optional<std::string> opt_text(const Json& object, const char* key) {
	const auto found = object.find(key);
	if (found == object.end() || !found->is_string()) return std::nullopt;
	return found->get<std::string>();
}

//期待値の binding (zod を通した後の形) → Binding
inline concordia::actio::Binding binding_of(const Json& value) {
	concordia::actio::Binding binding;
	binding.repo_path = opt_text(value, "repoPath").value_or("");
	binding.project = opt_text(value, "project").value_or("");
	binding.project_id = opt_text(value, "projectId").value_or("");
	binding.owner_id = opt_text(value, "ownerId").value_or("");
	binding.auth_mode = opt_text(value, "authMode");
	binding.token_env = opt_text(value, "tokenEnv");
	binding.subsidiary_id = opt_text(value, "subsidiaryId");
	binding.team_id = opt_text(value, "teamId");
	if (const auto found = value.find("teamCandidates"); found != value.end() && found->is_array()) {
		binding.team_candidates = found->get<std::vector<std::string>>();
	}
	return binding;
}

inline std::vector<concordia::actio::Binding> bindings_of(const Json& value) {
	std::vector<concordia::actio::Binding> out;
	for (const auto& item : value) out.push_back(binding_of(item));
	return out;
}

inline Json bindings_json(const std::vector<concordia::actio::Binding>& bindings) {
	Json out = Json::array();
	for (const auto& binding : bindings) out.push_back(concordia::actio::binding_json(binding));
	return out;
}

inline std::optional<concordia::actio::BindingScope> scope_of(const Json& value) {
	if (!value.is_object()) return std::nullopt;
	if (const auto project = opt_text(value, "project")) return concordia::actio::BindingScope::project(*project);
	if (const auto repo = opt_text(value, "repoPath")) return concordia::actio::BindingScope::repo_path(*repo);
	return std::nullopt;
}

//本物の HTTP で答える偽の Actio (127.0.0.1 のテスト用のポート)。道 ("GET /api/tasks"。クエリは含めない) ごとの答えを
//順に返し (最後の答えを繰り返す)、来た要求を覚える。答えの無い道は 404。
//Thread-safety: 答えるのはサーバーの糸で、mutex が守る。欄を直に読むのは、来る要求が無くなってから
struct FakeActio {
	std::mutex mutex;
	std::map<std::string, std::vector<std::pair<int, std::string>>> answers;
	std::map<std::string, std::size_t> served;
	std::vector<lapilli::http::ServerRequest> seen;
	std::unique_ptr<lapilli::http::Server> server;

	explicit FakeActio(std::uint16_t port) {
		lapilli::http::ServerOptions options;
		options.port = port;
		server = std::make_unique<lapilli::http::Server>(options, lapilli::http::synchronous([this](const lapilli::http::ServerRequest& request) {
			std::lock_guard lock(mutex);
			seen.push_back(request);
			const auto key = request.method + " " + request.path;
			const auto it = answers.find(key);
			if (it == answers.end() || it->second.empty()) return lapilli::http::ServerResponse::json(404, "{\"error\":\"not_found\"}");
			auto& index = served[key];
			const auto& answer = it->second[std::min(index++, it->second.size() - 1)];
			return lapilli::http::ServerResponse::json(answer.first, answer.second);
		}));
		server->listen();
		server->start();
	}
	~FakeActio() {
		server->stop();
		server->wait();
	}
	void answer(const std::string& route, std::vector<std::pair<int, std::string>> replies) {
		std::lock_guard lock(mutex);
		answers[route] = std::move(replies);
	}
	std::size_t count(const std::string& route) {
		std::lock_guard lock(mutex);
		return served[route];
	}
};

} // namespace actio_fixture
