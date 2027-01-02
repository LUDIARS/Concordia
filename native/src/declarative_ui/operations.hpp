// Domain: declarative-ui
// @spec MONAD の画面 / 3. 操作の一覧
// 画面の宣言が使える操作の一覧を、MONAD の画面の operations の形で出す。操作の表 (interfaces/catalog) と、個人の画面だけの操作 (custom_frontend/contract) から作る。
// Thread-safety: 純関数だけ
#pragma once
#include <lapilli/json.hpp>

#include <string>

namespace concordia::declarative_ui {

lapilli::Json operations_document();
//monad/interface/concordia.operations.json に置く文
std::string operations_text();

} // namespace concordia::declarative_ui
