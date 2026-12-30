// Domain: team-discussion-conversation
// リンク先の文書から本文を取り出す (TS 版 src/team-discussion-conversation/linked-document.ts・src/shared/html-markup.ts・
// src/rules/notion-source-public.ts の本文の取り出し。計画の決定 71、P9-11)。
//   - HTML は閉じていないタグがあっても入力の長さに比例する時間で終える
//   - PDF は pdftotext、Office は tika が PATH にあるときだけ。無ければ「読めなかった」とする
// Thread-safety: 関数だけ
#pragma once
#include <lapilli/url.hpp>

#include <atomic>
#include <chrono>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace concordia::discussion {

enum class DocumentType { html, text, pdf, docx, xlsx, pptx };
//content-type から。扱わない種類なら nullopt
std::optional<DocumentType> document_type(const std::optional<std::string>& content_type);

//人に見せる理由を持つ失敗。それ以外の失敗は一般の理由になる
class LinkUnavailable : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

//<title> の文。無ければ空
std::string html_title(const std::string& html);
std::string extract_html(const std::string& html, const lapilli::url::Url& url);
std::string extract_text(DocumentType type, const std::string& bytes, const lapilli::url::Url& url, std::chrono::milliseconds left, const std::atomic<bool>* cancel);

} // namespace concordia::discussion
