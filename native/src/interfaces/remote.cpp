// Domain: http-interface
#include "interfaces/remote.hpp"

#include "interfaces/slow_operations.hpp"
#include "shared/text.hpp"

#include <chrono>
#include <thread>

namespace concordia::interfaces {

namespace {

constexpr const char* kDefaultBaseUrl = "http://127.0.0.1:11111";
//審査への提出は Revisor の答えまで待つ
constexpr std::chrono::seconds kTimeout{120};
constexpr std::chrono::seconds kConnectTimeout{10};
//チェーンの続きを読み直す間隔と、答えの無いまま読み直す回数 (1 分)
constexpr std::int64_t kPollMs = 2000;
constexpr int kMaxLost = 30;
//期限の過ぎたチェーンを Cc が閉じるまでの余り
constexpr std::int64_t kSlackMs = 60'000;

using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;

ClientRequest request_for(const RemoteConfig& config, const Call& call, const std::optional<std::string>& admin_token) {
	ClientRequest request;
	request.method = call.method;
	request.url = config.base_url + call.path;
	request.headers = {{"accept", "application/json"}};
	if (call.body) {
		request.headers.emplace_back("content-type", "application/json");
		request.body = lapilli::json::stringify(*call.body);
	}
	if (!config.assistant_token.empty()) request.headers.emplace_back("x-concordia-assistant-token", config.assistant_token);
	else if (admin_token) request.headers.emplace_back("x-concordia-admin-token", *admin_token);
	else if (!config.client_token.empty()) request.headers.emplace_back("x-concordia-client-token", config.client_token);
	request.connect_timeout = kConnectTimeout;
	request.timeout = kTimeout;
	//別の所へ鍵を持って行かない
	request.redirect = lapilli::http::RedirectMode::error;
	return request;
}

Json body_of(const ClientResponse& response) { return lapilli::json::try_parse(response.body).value_or(Json(response.body)); }

Answer send_once(const RemoteConfig& config, const Fetch& fetch, const Call& call, const std::optional<std::string>& admin_token) {
	Answer out;
	try {
		const auto response = fetch(request_for(config, call, admin_token));
		out.status = response.status;
		out.ok = response.ok();
		out.body = body_of(response);
		//handler_timeout は、答える期限が過ぎただけで、仕事は続く。500 と 504 も、途中までした後かもしれない
		const bool timed_out = out.status == 503 && out.body.is_object() && out.body.value("error", Json()) == Json("handler_timeout");
		out.unknown = call.method != "GET" && (timed_out || out.status == 500 || out.status == 504);
	} catch (const std::exception& failure) {
		//読むだけならもう一度、書く物は送った後に答えを失ったこともあるので、同じ ID で送り直すか一覧で確かめる
		out.unknown = call.method != "GET";
		out.body = Json{{"error", call.method == "GET" ? "unreachable" : "result_unknown"}, {"detail", failure.what()}};
	}
	return out;
}

// ---- チェーン

std::string text_at(const Json& value, const char* key) {
	if (!value.is_object()) return {};
	const auto found = value.find(key);
	return found != value.end() && found->is_string() ? found->get<std::string>() : std::string();
}
bool is_envelope(const Json& value) { return !text_at(value, "chainState").empty() && !text_at(value, "chain").empty(); }
std::string refusal_code(const Json& value) {
	const auto error = value.is_object() ? value.find("error") : value.end();
	return value.is_object() && error != value.end() ? text_at(*error, "code") : std::string();
}

//終わった封筒を、同じ口が一度に答えたときの形にする
Answer settled(const Json& envelope) {
	Answer out;
	const auto data = envelope.find("data");
	if (data != envelope.end() && data->is_object() && data->contains("status") && data->at("status").is_number_integer()) {
		out.status = data->at("status").get<int>();
		out.ok = out.status >= 200 && out.status < 300;
		out.unknown = out.status >= 500 && text_at(envelope, "chainState") != "succeeded" && data->value("answer", Json()) != Json{{"error", "busy"}};
		out.body = data->contains("answer") ? data->at("answer") : Json::object();
		return out;
	}
	//期限が過ぎたか、途中で Cc が再起動した
	out.unknown = true;
	out.body = Json{{"error", "result_unknown"}, {"detail", "Cc の仕事の終わりを確かめられません (" + text_at(envelope, "chainState") + ")"}};
	return out;
}

struct Chained {
	const RemoteConfig& config;
	const Fetch& fetch;
	const std::optional<std::string>& admin_token;
	std::string chain = shared::random_uuid();

	[[nodiscard]] std::optional<Json> ask(const Call& call) const {
		try {
			return body_of(fetch(request_for(config, call, admin_token)));
		} catch (const std::exception&) {
			return std::nullopt;
		}
	}
	[[nodiscard]] Call reading() const { return {"GET", "/api/chains/" + chain + "/1?afterSeq=0", std::nullopt}; }
	void rest() const {
		if (config.sleep) config.sleep(kPollMs);
		else std::this_thread::sleep_for(std::chrono::milliseconds(kPollMs));
	}

	//まだ始めていないチェーンを読んで、Cc がチェーンを受けるかを確かめる
	[[nodiscard]] bool taken() const { return refusal_code(ask(reading()).value_or(Json())) == "CHAIN_NOT_FOUND"; }

	//始めて、終わりまで読む
	[[nodiscard]] Answer run(Call call, std::int64_t timeout_ms) const {
		if (!call.body) call.body = Json::object();
		(*call.body)["ctx"] = Json{{"chain", chain}, {"call", "1"}, {"unitLimit", 256}};
		bool started = false;
		int lost = 0;
		for (std::int64_t waited = 0; waited <= timeout_ms + kSlackMs; waited += kPollMs) {
			//始める要求の答えを受け取れなかった間は、同じ番号で送り直す。二度は動かない
			auto got = send_once(config, fetch, started ? reading() : call, admin_token);
			if (is_envelope(got.body)) {
				started = true;
				lost = 0;
				if (text_at(got.body, "chainState") != "pending") return settled(got.body);
			} else {
				if (!started && lost == 0 && got.status != 0) return got;	//始める前に断られた
				const bool later = got.status == 0 || got.status == 429 || got.status == 503;
				if (!later || ++lost > kMaxLost) return gone();
			}
			rest();
		}
		return gone();
	}
	[[nodiscard]] static Answer gone() {
		Answer out;
		out.unknown = true;
		out.body = Json{{"error", "result_unknown"}, {"detail", "Cc の仕事の続きを受け取れません"}};
		return out;
	}
};

} // namespace

RemoteConfig read_remote_config(const config::Env& env) {
	RemoteConfig out;
	out.base_url = config::trim(env.get("CONCORDIA_BASE_URL").value_or(""));
	if (out.base_url.empty()) out.base_url = kDefaultBaseUrl;
	while (out.base_url.ends_with('/')) out.base_url.pop_back();
	out.client_token = config::trim(env.get("CONCORDIA_CLIENT_TOKEN").value_or(""));
	out.assistant_token = config::trim(env.get("CONCORDIA_ASSISTANT_TOKEN").value_or(""));
	return out;
}

Answer send(const RemoteConfig& config, const Fetch& fetch, const Call& call, const std::optional<std::string>& admin_token) {
	const auto* const slow = find_slow_operation(call.method, std::string_view(call.path).substr(0, call.path.find('?')));
	if (slow != nullptr && (!call.body || call.body->is_object())) {
		const Chained chained{config, fetch, admin_token};
		if (chained.taken()) return chained.run(call, slow->timeout_ms);
	}
	return send_once(config, fetch, call, admin_token);
}

} // namespace concordia::interfaces
