// Domain: service-chain
// Memoria の一度だけ答える操作 (契約の番号 0x0e)。Memoria の spec/interface/service-link.md「呼ばれる操作」が正。
// 日のまとめ (daily_goals/journal) と記事の登録 (knowledge/delivery) が使う HTTP の要求を、対になる操作に読み替える。
// どちらも HTTP の status と本文で読むので、断りも HTTP の口と同じ status にして返す。どの操作も、同じ要求を送り直して二つにならない。
#pragma once
#include "chain/single_call.hpp"

#include <lapilli/http/client.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::chain {

inline constexpr const char* kMemoriaService = "memoria";
inline constexpr SinglePeer kMemoriaPeer{.service = kMemoriaService, .contract_version = 1, .unauthenticated = 0x0e02};
//要求の上限。1 つの要求で送れる大きさ (1 MiB) から、資格とヘッダーの分を引いた。超えたら HTTP の口で送る
inline constexpr std::size_t kLargestMemoriaRequest = std::size_t{960} * 1024;

struct MemoriaCall {
	std::uint16_t operation = 0;
	lapilli::Json params;
};
//対になる操作が無いか、項目がこの操作の形でなければ nullopt。path は /api/ から
std::optional<MemoriaCall> memoria_call(std::string_view method, std::string_view path, const std::string& body);

using HttpFetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;
//base (Memoria の HTTP の口) への要求のうち、対になる操作がある物を caller で頼む。残りとほかの宛先は http で頼む。
//届かない・答えが無いは FetchError。HTTP の口で頼み直すことはしない。返した関数は thread-safe (http が thread-safe なら)
HttpFetch memoria_fetch(SingleCaller caller, std::string base, HttpFetch http);

} // namespace concordia::chain
