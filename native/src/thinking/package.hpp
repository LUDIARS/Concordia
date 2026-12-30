// Domain: delegated-thinking
// 考える仕事を環境へ渡す包みと、返ってきた答えの形 (契約 cc-thinking/1、spec/feature/delegated-thinking.md)。
// 包みは 1 つの JSON の文字列で、SHA-256 で照らす。1 回の通信に収まるよう、同じ大きさに切って順に渡す。
// Thread-safety: 純関数だけ
#pragma once
#include "thinking/desk.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <variant>

namespace concordia::thinking {

inline constexpr const char* kContract = "cc-thinking/1";
inline constexpr std::size_t kPartBytes = std::size_t{512} * 1024;	//base64 にしても、1 MiB の通信に収まる
inline constexpr std::size_t kMaxPackageBytes = std::size_t{32} * 1024 * 1024;
inline constexpr std::size_t kMaxReplyBytes = std::size_t{900} * 1024;

//渡す文字列。feature・key などの管制の都合は入れない
std::string pack(const Work& work);
std::string pack(const ReadWork& work);

//環境が返した答え。text と pages は環境の言い分で、引用や許可は頼んだ機能が確かめる
struct Verdict {
	Reply reply;
	Json usage;	//{input_tokens, output_tokens, …}。金額を出せない契約なら null
};
//受けられなければ、断る符号。形のある答えを求めた仕事で JSON が壊れていれば、断らずに invalid_json の失敗にする
//reading は読む仕事。モデルの名前は要らない
std::variant<Verdict, std::string> read_verdict(const Json& body, bool structured, bool reading = false);

Json reply_json(const Reply& reply);
Reply reply_of(const Json& value);

} // namespace concordia::thinking
