// Domain: http-interface
#include "interfaces/remote.hpp"

#include <chrono>

namespace concordia::interfaces {

namespace {

constexpr const char* kDefaultBaseUrl = "http://127.0.0.1:11111";
//審査への提出は Revisor の答えまで待つ
constexpr std::chrono::seconds kTimeout{120};
constexpr std::chrono::seconds kConnectTimeout{10};

} // namespace

RemoteConfig read_remote_config(const config::Env& env) {
	RemoteConfig out;
	out.base_url = config::trim(env.get("CONCORDIA_BASE_URL").value_or(""));
	if (out.base_url.empty()) out.base_url = kDefaultBaseUrl;
	while (out.base_url.ends_with('/')) out.base_url.pop_back();
	out.client_token = config::trim(env.get("CONCORDIA_CLIENT_TOKEN").value_or(""));
	return out;
}

Answer send(const RemoteConfig& config, const Fetch& fetch, const Call& call, const std::optional<std::string>& admin_token) {
	lapilli::http::ClientRequest request;
	request.method = call.method;
	request.url = config.base_url + call.path;
	request.headers = {{"accept", "application/json"}};
	if (call.body) {
		request.headers.emplace_back("content-type", "application/json");
		request.body = lapilli::json::stringify(*call.body);
	}
	if (admin_token) request.headers.emplace_back("x-concordia-admin-token", *admin_token);
	else if (!config.client_token.empty()) request.headers.emplace_back("x-concordia-client-token", config.client_token);
	request.connect_timeout = kConnectTimeout;
	request.timeout = kTimeout;
	//別の所へ鍵を持って行かない
	request.redirect = lapilli::http::RedirectMode::error;
	Answer out;
	try {
		const auto response = fetch(request);
		out.status = response.status;
		out.ok = response.ok();
		out.body = lapilli::json::try_parse(response.body).value_or(Json(response.body));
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

} // namespace concordia::interfaces
