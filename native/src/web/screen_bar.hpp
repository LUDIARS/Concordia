// Domain: http-interface
// C++ が HTML を返す画面 (ループ・運営・ワークフロー・個人の画面・接続の申請) の上に、同じ見た目で出す帯。5 つの画面を行き来する道だけを持つ。
// 色は、置く側の変数 (--sheet・--line・--ink・--soft・--act・--wash) を使う。幅は --screens-width で変えられる。
// Thread-safety: 純関数だけ。
#pragma once
#include <string>
#include <string_view>

namespace concordia::web {

enum class Screen { loops, operations, workflows, fronts, joins };

//この Cc で開ける画面。開けない物は hidden で置く (/loops は読んだ中身で分かってから出す)
struct Screens {
	bool loops = false;
	bool operations = false;	//運営と、その下のワークフロー
	bool fronts = false;	//個人の画面の登録と接続
	bool joins = false;	//拠点からの接続の申請
};

std::string_view screen_bar_style();
std::string screen_bar(Screen current, const Screens& available);

} // namespace concordia::web
