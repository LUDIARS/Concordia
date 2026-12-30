// Domain: taskflow
// String#localeCompare (Node の ICU の root の照合) と Date.parse の、Cc が使う範囲だけの近似。
// TS 版の taskflow は棚卸しの並べ (createdAt・id) と一覧の並べ (project・title) に localeCompare を使う。
// C++ 版は ICU を持たないので、次の規則で近似する (計画の決定 39):
//   - 1 段目: 空白 < 記号 (ASCII・全角・CJK の記号) < 数字 < ラテン文字 (大小を区別しない) < その他 < かな (カタカナは
//     ひらがなと同じ) < 漢字 (コードポイント順。ICU の root の暗黙の重みと同じ順)。全角の英数字は半角と同じ
//   - 2 段目 (1 段目が同じとき): 小文字 < 大文字、ひらがな < カタカナ、半角 < 全角
//   - 3 段目: コードポイント (同じ文字列だけが 0)
// ISO の時刻・UUID・英数字の名前は ICU と同じ順になる。かなの濁点・長音、アクセント付きのラテン文字などは ICU と違いうる。
#pragma once
#include <cstdint>
#include <optional>
#include <string_view>

namespace concordia::taskflow {

//a.localeCompare(b) の符号 (-1 / 0 / 1)
int locale_compare(std::string_view a, std::string_view b);

//Date.parse の近似。ISO の日時 (時差つき) と日付だけ ("YYYY-MM-DD" は UTC の 0 時) を読む。
//時差の無い日時 (TS 版は Cc の地方時で読む) とそれ以外は nullopt (TS 版の NaN と同じに扱う)
std::optional<std::int64_t> js_date_parse(std::string_view text);

} // namespace concordia::taskflow
