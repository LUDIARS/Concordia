// Domain: gen5-flow
// Excubitor のサービス一覧 (GET /api/v1/services)。TS 版 adapters/excubitor-services.ts の写し。
// 一覧の読み方と base URL は Excubitor の読み取り (excubitor/client、TS 版 excubitor/client.ts) と同じものを使う。
// 待つ上限は 5 秒 (TS 版 runtime の EXCUBITOR_TIMEOUT_MS)。
#pragma once
#include "gen5/status_service.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace concordia::gen5 {

//応答の本体 → 一覧 (純関数)。形が違えば throw
std::vector<ExcubitorService> parse_excubitor_services(const std::string& body);

struct HttpGet {
	//200 の本体。届かない・200 以外は nullopt
	std::function<std::optional<std::string>(const std::string& url, std::int64_t timeout_ms)> get;
};

class ExcubitorServices final : public ServiceSource {
public:
	ExcubitorServices(std::string base_url, std::int64_t timeout_ms = 5000, HttpGet http = {});
	std::vector<ExcubitorService> services() const override;

private:
	std::string base_url_;
	std::int64_t timeout_ms_;
	HttpGet http_;
};

//excubitor::excubitor_base_url と同じ (CONCORDIA_EXCUBITOR_URL → EXCUBITOR_URL → http://127.0.0.1:17332)
std::string excubitor_base_url(const std::function<std::optional<std::string>(const char*)>& env);

} // namespace concordia::gen5
