// Domain: auto-loop
#include "auto_loop/brief.hpp"

#include "auto_loop/gate.hpp"
#include "shared/redact.hpp"

#include <lapilli/text.hpp>

namespace concordia::auto_loop {

namespace {

constexpr long long kBriefMax = 8000;	//台帳の約束 (JS の長さ)
constexpr long long kTitleMax = 300;
constexpr const char* kCut = "\n（以降は省略。全文は Actio の参照で読む）";

//題名は 1 行に収める。改行で、ほかの行 (人間の回答など) に見せかけられないように
std::string one_line(std::string text) {
	for (auto& c : text) {
		if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) c = ' ';
	}
	for (const std::string_view mark : {"\xE2\x80\xA8", "\xE2\x80\xA9", "\xC2\x85"}) {
		for (auto at = text.find(mark); at != std::string::npos; at = text.find(mark, at)) text.replace(at, mark.size(), " ");
	}
	return text;
}

} // namespace

std::string brief(const BriefInput& input) {
	using lapilli::text::js_length;
	using lapilli::text::js_slice;
	std::string out = "[オートループ] Actio の作業 1 件です。\n";
	out += "- プロジェクト: " + input.project_code + " (" + input.project_name + ")\n";
	if (input.repo_origin) out += "- リポジトリ: " + *input.repo_origin + "\n";
	out += "- Actio の参照: " + input.reference + "\n";
	out += "- 題名: " + js_slice(one_line(shared::redact_secrets(input.title)), 0, kTitleMax) + "\n\n";
	out += "Actio の参照を取得して合意済みの範囲を実装する。\n";
	out += "オートループによる依頼です。変更と Revisor local PR 提出まで進めてください。\n";
	out += "この依頼にテスト実行、サービス操作、マージの許可は含まれません。人間の明示許可を確認してください。\n";
	if (input.approval) {
		out += "\n着手前点検に対する人間の回答 (範囲: " + scope_label(input.approval->scope) + ")\n" + input.approval->answer + "\n";
		out += "この承認は、この作業のこの範囲だけに効きます。回答に条件があれば、それを守ってください。\n";
		out += "承認されたのは下の本文です。Actio の今の本文と違っていたら、進めずに人の判断を求めてください。\n";
		out += "この範囲の外で、";
	} else {
		out += "\n";
	}
	out += "元に戻せない操作・データの削除や移行・費用・外への公開・秘密の扱い・製品の判断が要ると分かったら、行わずに人の判断を求めてください。\n";
	out += "\n--- 作業の本文 ---\n";
	const auto body = shared::redact_secrets(input.body);
	const auto left = kBriefMax - static_cast<long long>(js_length(out));
	if (static_cast<long long>(js_length(body)) <= left) return out + body;
	return out + js_slice(body, 0, left - static_cast<long long>(js_length(kCut))) + kCut;
}

} // namespace concordia::auto_loop
