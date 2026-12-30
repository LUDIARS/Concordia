// Domain: service-chain
// 本体の JSON (lapilli::Json) と、通信の部品の JSON (portus::Json) の間の写し。
// portus の数は小数の 1 種類だけなので、整数で表せる数は整数に戻す (契約の数は ±(2^53 - 1) の整数だけ)。
#pragma once
#include <lapilli/json.hpp>
#include <portus/json.hpp>

namespace concordia::chain {

portus::Json to_portus(const lapilli::Json& value);
lapilli::Json from_portus(const portus::Json& value);

} // namespace concordia::chain
