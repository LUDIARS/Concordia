// Domain: execution-worker
// 秘匿値を含むファイルを、この利用者だけが読める形で置く。
// 途中で落ちても、半分だけのファイルは残さない (別の名前に書いてから替える)。書けなければ std::runtime_error (中身は載せない)
#pragma once
#include <string>
#include <string_view>

namespace concordia::worker {

void write_secret_file(const std::string& path, std::string_view text);

} // namespace concordia::worker
