// Domain: declarative-ui
// 画面の資源。native/ui と native/examples/custom_frontend/cc-front.js を、組み立ての時に入れる (cmake/EmbedText.cmake)。
#pragma once
#include <string>

namespace concordia::declarative_ui::assets {

std::string page_html();
std::string page_script();
std::string declaration_script();
std::string screen_script();
std::string screen_style();
std::string front_script();	//通信だけの部品。個人の画面と同じ物
std::string declarations();	//まとめ・シーン・パーツの宣言を 1 つの並びにした JSON

} // namespace concordia::declarative_ui::assets
