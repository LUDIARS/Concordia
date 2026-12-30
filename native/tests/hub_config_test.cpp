// Domain: service-hub
#include "hub/hub_config.hpp"

#include <lapilli/test/check.hpp>

#include <map>

using namespace concordia::hub;
using lapilli::Json;

namespace {

SecretTaker table(std::map<std::string, std::string> values, std::vector<std::string>* taken = nullptr) {
	return [values = std::move(values), taken](std::string_view name) -> std::optional<std::string> {
		if (taken) taken->emplace_back(name);
		const auto it = values.find(std::string(name));
		if (it == values.end()) return std::nullopt;
		return it->second;
	};
}

bool throws(const Json& value) {
	try {
		parse_hub_config(value, table({}));
	} catch (const HubConfigError&) {
		return true;
	}
	return false;
}

} // namespace

LAPILLI_TEST("既定は 60 秒ごと、待つ上限 5 秒") {
	const auto config = parse_hub_config(Json::parse(R"({"services":[]})"), table({}));
	LAPILLI_CHECK_EQ(config.interval_ms, std::int64_t{60'000});
	LAPILLI_CHECK_EQ(config.timeout_ms, std::int64_t{5'000});
}

LAPILLI_TEST("鍵は tokenEnv の env から取り出す") {
	std::vector<std::string> taken;
	const auto config = parse_hub_config(Json::parse(R"({"services":[
		{"code":"actio","name":"Actio","url":"http://127.0.0.1:8787/","tokenEnv":"CONCORDIA_HUB_TOKEN_ACTIO"},
		{"code":"revisor","url":"https://revisor.example.test"}
	]})"), table({{"CONCORDIA_HUB_TOKEN_ACTIO", "k1"}}, &taken));
	LAPILLI_CHECK_EQ(config.services.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(config.services[0].token.value_or(""), std::string("k1"));
	LAPILLI_CHECK_EQ(config.status_url(config.services[0]), std::string("http://127.0.0.1:8787/v1/hub/status"));
	LAPILLI_CHECK_EQ(config.services[1].name, std::string("revisor"));
	LAPILLI_CHECK(!config.services[1].token.has_value());
	LAPILLI_CHECK_EQ(taken.size(), std::size_t{1});
	LAPILLI_CHECK(config.find("revisor") != nullptr);
	LAPILLI_CHECK(config.find("none") == nullptr);
}

LAPILLI_TEST("合わない設定は起動の時点で拒む") {
	LAPILLI_CHECK(throws(Json::parse(R"({})")));
	LAPILLI_CHECK(throws(Json::parse(R"({"services":[{"code":"Actio","url":"http://x"}]})")));
	LAPILLI_CHECK(throws(Json::parse(R"({"services":[{"code":"a","url":"ftp://x"}]})")));
	LAPILLI_CHECK(throws(Json::parse(R"({"services":[{"code":"a","url":"http://x"},{"code":"a","url":"http://y"}]})")));
	LAPILLI_CHECK(throws(Json::parse(R"({"services":[{"code":"a","url":"http://x","tokenEnv":"UNSET_TOKEN"}]})")));
	LAPILLI_CHECK(throws(Json::parse(R"({"services":[{"code":"a","url":"http://x","tokenEnv":"lower"}]})")));
	LAPILLI_CHECK(throws(Json::parse(R"({"intervalMs":10,"services":[]})")));
}
