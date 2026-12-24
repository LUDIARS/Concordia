// Domain: http-interface
// C++ 版が写さない (または写すかを決めていない) 口に、理由付きの 404 を返す (計画の §5 の表、決定 51、P8)。
// Web の画面が呼ぶ口のうち、C++ 版に無いものを「どれも同じ not_found」で返すと、画面からは壊れたのか写していないのかが分からない。
// 表に載せた道 (その道そのものか、その下) には 404 {"error": "not_ported", "detail": "<理由>"} を返す。
// 道は全部の口の後ろで見るので、C++ 版が持つ口を隠さない。表に無い道は今まで通り呼ぶ側の 404 not_found。
// Thread-safety: thread-safe (状態を持たない)
#pragma once
#include <lapilli/http/server.hpp>

#include <optional>
#include <string_view>

namespace concordia::http {

//表に載った道なら理由、無ければ nullopt
std::optional<std::string_view> not_ported_reason(std::string_view path);

std::optional<lapilli::http::ServerResponse> handle_not_ported(const lapilli::http::ServerRequest& request);

} // namespace concordia::http
