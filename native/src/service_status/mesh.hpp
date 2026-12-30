// Domain: service-status
// @spec 子会社別のサービス稼働チャンネル
// Excubitor の /api/v1/federation/mesh と /api/v1/peers を、死活の表にする (TS 版 client.ts の parseMesh)。
// 型に合わない・拠点が曖昧なものは MeshError で拒む。ホスト名は外へ出さない (CC-SS-01 CC-SS-04 CC-SS-07)。
#pragma once
#include "service_status/snapshot.hpp"

#include <lapilli/json.hpp>

#include <stdexcept>
#include <string>

namespace concordia::service_status {

class MeshError : public std::runtime_error {
public:
	//what() は TS 版と同じ符号 ("registered_site_unavailable" など)。型の不一致は "invalid_mesh"
	explicit MeshError(const std::string& code) : std::runtime_error(code) {}
};

StatusSnapshot parse_mesh(const lapilli::Json& raw);

} // namespace concordia::service_status
