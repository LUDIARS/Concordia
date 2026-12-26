// Domain: nexus-intake
// 明らかな鍵の形を見つける (Nexus から受ける文を断るため)。伏せて残すのではなく、見つかったら受けない。
// 頭の決まった鍵 (sk-・ghp_ など)・秘密鍵の PEM・JWT・Bearer・URL の中の合い言葉・「token = 長い英数字」の形だけを見る。
// 保険であって、鍵が無いことの証明ではない (短い合い言葉や、見たことのない形の鍵は見つからない)。
// Thread-safety: 状態を持たない関数だけ。
#pragma once
#include <optional>
#include <string_view>

namespace concordia::nexus {

//見つかった形の名前 (値は返さない)。無ければ nullopt
std::optional<std::string_view> find_secret_shape(std::string_view text);

} // namespace concordia::nexus
