// Domain: service-chain
// サービス共通操作契約の版 2 (AIFormat protocol/service-operations.md) のうち、サービスの起動・停止・再起動を頼む分。
// 版 1 と違うのは、ctx の unitLimit と、flow を通さない origin (by と entry)。残りの型は運営エンジンの読み取りを使う (ana/contract)。
#pragma once
#include "ana/contract/messages.hpp"
#include "excubitor/service_work.hpp"

#include <celeritas/outgoing.hpp>

#include <cstdint>
#include <optional>
#include <string>

namespace concordia::chain {

inline constexpr std::uint16_t kOperationsVersion = 2;
inline constexpr std::uint16_t kDescribe = 0x0301;
inline constexpr std::uint16_t kExecute = 0x0302;
//サービス共通操作契約の error の番号 (分岐に使う分)
inline constexpr std::uint16_t kUnauthenticated = 0x0302;
inline constexpr std::uint16_t kForbidden = 0x0304;
inline constexpr std::uint16_t kPinMismatch = 0x0307;
inline constexpr std::uint16_t kBusy = 0x0311;
inline constexpr std::uint16_t kUnavailable = 0x0312;

//Concordia が根 (1) で、その下の単位を 1 つずつ渡す。Excubitor が使うのは 7 つまで (service-control.md)
inline constexpr int kUnitLimit = 16;

//origin。親の無い操作だけなので、root は run と同じ。by と entry は決まった語だけで、人の名前は入れない
struct Start {
	std::string by;	//person | service
	std::string entry;	//confirm | ex-run | ex-reboot | checkout-deploy
	std::string run;	//Concordia がその一回の仕事に付けた番号
};
//仕事の種類 (excubitor/service_work.hpp) → 始まり方。知らない種類は nullopt
std::optional<Start> start_of(const std::string& kind, const std::string& run);

struct ExecuteOrder {
	std::string tenant;
	std::string project;
	std::string chain;
	std::string call;
	ana::Target target;
	Start start;
	std::string step;
	std::string idem;
	std::string input_hash;
	lapilli::Json args = lapilli::Json::object();
	std::int64_t accept_by = 0;
	std::int64_t deadline = 0;
	std::int64_t wait_ms = 1000;
	std::optional<std::string> previous_kick;
};
lapilli::Json to_json(const ExecuteOrder& order);
lapilli::Json describe_params(const std::string& tenant, const std::string& project, const std::string& chain, const std::string& service);

//service.start など
const char* subject_of(excubitor::ServiceAction action);

//error の番号 → 人が読む理由。相手の message は載せない
std::string refusal_text(const celeritas::Refused& refused);

} // namespace concordia::chain
