// Domain: team-discussion-conversation
#include "discussion/document.hpp"

#include "discussion/policy.hpp"
#include "shared/unicode.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/fs.hpp>
#include <lapilli/process.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <vector>

namespace concordia::discussion {

using lapilli::text::ascii_lower;
using lapilli::text::js_trim;

namespace {

constexpr auto kNone = std::string::npos;

bool word(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
//語の終わりか (正規表現の \b)。位置 at の手前は語の字とする
bool word_ends(std::string_view text, std::size_t at) { return at >= text.size() || !word(text[at]); }

//at から始まる JS の空白 (\s) を読み飛ばした位置
std::size_t skip_spaces(std::string_view text, std::size_t at) {
	while (at < text.size()) {
		const auto lead = static_cast<unsigned char>(text[at]);
		const std::size_t size = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
		const auto point = shared::to_code_points(text.substr(at, size));
		if (point.size() != 1 || !is_js_space(point[0])) return at;
		at += size;
	}
	return at;
}

//元の文と、小文字にした写し (位置は同じ)
struct Html {
	explicit Html(std::string source) : text(std::move(source)), lower(ascii_lower(text)) {}
	std::string text;
	std::string lower;
	[[nodiscard]] std::string slice(std::size_t from, std::size_t to = kNone) const { return text.substr(from, to == kNone ? kNone : to - from); }
};

struct Section {
	std::size_t start = 0;
	std::size_t content_start = 0;
	std::size_t content_end = 0;
	std::size_t end = 0;
};

std::size_t find_open(const Html& html, const std::string& tag, std::size_t from, bool prefix) {
	const auto open = "<" + tag;
	for (auto at = html.lower.find(open, from); at != kNone; at = html.lower.find(open, at + 1)) {
		if (prefix || word_ends(html.lower, at + open.size())) return at;
	}
	return kNone;
}

//最初の、閉じている節
std::optional<Section> find_section(const Html& html, std::initializer_list<std::string> tags, bool last_close, bool prefix) {
	std::optional<Section> first;
	for (const auto& tag : tags) {
		const auto open = find_open(html, tag, 0, prefix);
		if (open == kNone || (first && first->start < open)) continue;
		const auto open_end = html.text.find('>', open + tag.size() + 1);
		if (open_end == kNone) continue;
		const auto closing = "</" + tag + ">";
		auto close = html.lower.find(closing, open_end + 1);
		if (close == kNone) continue;
		if (last_close) close = html.lower.rfind(closing);
		first = Section{open, open_end + 1, close, close + closing.size()};
	}
	return first;
}

//閉じている節を前から順に落とす。comments なら <!-- --> も落とす。閉じる印を探すのはタグごとに 1 度だけ前へ進む
std::string remove_sections(const Html& html, const std::vector<std::string>& tags, bool prefix, bool comments) {
	std::map<std::string, std::size_t> closes;
	std::string out;
	std::size_t offset = 0;
	std::size_t at = 0;
	while (true) {
		at = html.text.find('<', at);
		if (at == kNone) break;
		std::optional<std::string> tag;
		std::size_t opened = 0;
		if (comments && html.text.compare(at, 4, "<!--") == 0) {
			tag = "";
			opened = at + 4;
		} else {
			for (const auto& name : tags) {
				if (html.lower.compare(at + 1, name.size(), name) == 0 && (prefix || word_ends(html.lower, at + 1 + name.size()))) {
					tag = name;
					opened = at + 1 + name.size();
					break;
				}
			}
		}
		if (!tag) {
			++at;
			continue;
		}
		const auto closing = tag->empty() ? std::string("-->") : "</" + *tag + ">";
		const auto known = closes.find(*tag);
		auto close = known == closes.end() ? std::optional<std::size_t>() : std::optional(known->second);
		if (!close || (*close != kNone && *close < opened)) close = html.lower.find(closing, opened);
		closes[*tag] = *close;
		if (*close == kNone) {
			at = opened;
			continue;
		}
		out += html.slice(offset, at);
		offset = *close + closing.size();
		at = offset;
	}
	return out + html.text.substr(offset);
}

bool has_password_input(const Html& html) {
	for (auto start = find_open(html, "input", 0, false); start != kNone;) {
		const auto end = std::min(html.text.find('>', start + 6), html.text.size());
		//\btype\s*=\s*["']?password\b
		const auto attributes = std::string_view(html.lower).substr(start + 6, end - start - 6);
		for (auto at = attributes.find("type"); at != kNone; at = attributes.find("type", at + 1)) {
			if (at > 0 && word(attributes[at - 1])) continue;
			auto next = skip_spaces(attributes, at + 4);
			if (next >= attributes.size() || attributes[next] != '=') continue;
			next = skip_spaces(attributes, next + 1);
			if (next < attributes.size() && (attributes[next] == '"' || attributes[next] == '\'')) ++next;
			if (attributes.substr(next, 8) == "password" && word_ends(attributes, next + 8)) return true;
		}
		start = end == html.text.size() ? kNone : find_open(html, "input", end + 1, false);
	}
	return false;
}

std::string decode_entities(const std::string& text) {
	static const std::map<std::string, std::string> kNames = {{"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", " "}};
	const auto digit = [](char c) { return c >= '0' && c <= '9'; };
	const auto hex = [&](char c) { return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); };
	const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
	std::string out;
	for (std::size_t at = 0; at < text.size();) {
		if (text[at] != '&') {
			out += text[at++];
			continue;
		}
		auto end = at + 1;
		const auto run = [&](const auto& accepts) {
			const auto from = end;
			while (end < text.size() && accepts(text[end])) ++end;
			return end > from && end < text.size() && text[end] == ';';
		};
		std::optional<std::string> replaced;
		if (end < text.size() && text[end] == '#') {
			++end;
			const bool is_hex = end < text.size() && (text[end] == 'x' || text[end] == 'X');
			if (is_hex) ++end;
			const auto from = end;
			if (is_hex ? run(hex) : run(digit)) {
				std::uint64_t point = 0;
				for (auto i = from; i < end && point <= 0x10FFFF; ++i) {
					const char c = text[i];
					point = point * (is_hex ? 16 : 10) + static_cast<std::uint64_t>(digit(c) ? c - '0' : (c | 0x20) - 'a' + 10);
				}
				if (point <= 0x10FFFF) {
					const char32_t c = point >= 0xD800 && point <= 0xDFFF ? 0xFFFD : static_cast<char32_t>(point);
					replaced = shared::from_code_points(std::u32string(1, c));
				}
			}
		} else if (run(letter)) {
			const auto found = kNames.find(ascii_lower(text.substr(at + 1, end - at - 1)));
			if (found != kNames.end()) replaced = found->second;
		}
		if (replaced) {
			out += *replaced;
			at = end + 1;
		} else {
			out += text[at++];
		}
	}
	return out;
}

//<br> と、段落などの終わりを改行にする
std::string break_lines(const std::string& source) {
	static constexpr std::array<std::string_view, 12> kBlocks = {"p", "div", "li", "h1", "h2", "h3", "h4", "h5", "h6", "blockquote", "pre", "tr"};
	const Html html(source);
	std::string out;
	for (std::size_t at = 0; at < source.size();) {
		if (source[at] != '<') {
			out += source[at++];
			continue;
		}
		if (html.lower.compare(at, 3, "<br") == 0) {
			auto end = skip_spaces(html.lower, at + 3);
			if (end < source.size() && source[end] == '/') ++end;
			if (end < source.size() && source[end] == '>') {
				out += '\n';
				at = end + 1;
				continue;
			}
		}
		if (html.lower.compare(at, 2, "</") == 0) {
			const auto block = std::find_if(kBlocks.begin(), kBlocks.end(), [&](std::string_view name) {
				return html.lower.compare(at + 2, name.size(), name) == 0 && at + 2 + name.size() < source.size() && source[at + 2 + name.size()] == '>';
			});
			if (block != kBlocks.end()) {
				out += '\n';
				at += block->size() + 3;
				continue;
			}
		}
		out += source[at++];
	}
	return out;
}

std::string strip_tags(const std::string& html) {
	std::string out;
	std::size_t offset = 0;
	while (offset < html.size()) {
		const auto start = html.find('<', offset);
		if (start == kNone) break;
		const auto end = html.find('>', start + 1);
		if (end == kNone) break;
		out += html.substr(offset, (end == start + 1 ? end + 1 : start) - offset);
		offset = end + 1;
	}
	return out + (offset < html.size() ? html.substr(offset) : std::string());
}

//空白の並び (半角・タブ・改行しない空白) を 1 つにし、空の行を落とす
std::string tidy(const std::string& text) {
	std::string folded;
	bool space = false;
	for (std::size_t at = 0; at < text.size();) {
		const std::size_t size = text[at] == ' ' || text[at] == '\t' ? 1 : text.compare(at, 2, "\xC2\xA0") == 0 ? 2 : 0;
		if (size > 0) {
			if (!space) folded += ' ';
			space = true;
			at += size;
			continue;
		}
		space = false;
		folded += text[at++];
	}
	std::vector<std::string> lines;
	for (const auto& line : lapilli::text::split(folded, '\n')) {
		if (auto kept = js_trim(line); !kept.empty()) lines.push_back(std::move(kept));
	}
	return lapilli::text::js_join(lines, "\n");
}

//class="… notion-page-content …" の始まり
std::size_t notion_content(const Html& html) {
	constexpr std::string_view kClass = "class=\"";
	constexpr std::string_view kName = "notion-page-content";
	for (auto at = html.lower.find(kClass); at != kNone; at = html.lower.find(kClass, at + 1)) {
		const auto from = at + kClass.size();
		const auto value = std::string_view(html.lower).substr(from, std::min(html.lower.find('"', from), html.lower.size()) - from);
		for (auto name = value.find(kName); name != kNone; name = value.find(kName, name + 1)) {
			if ((name == 0 || !word(value[name - 1])) && word_ends(value, name + kName.size())) return at;
		}
	}
	return kNone;
}

struct Page {
	std::string title;
	std::string text;
};
Page read_page(const std::string& source) {
	const Html html(source);
	const auto title_section = find_section(html, {"title"}, false, true);
	auto raw = js_trim(decode_entities(title_section ? html.slice(title_section->content_start, title_section->content_end) : std::string()));
	const Html cleaned(remove_sections(html, {"script", "style", "noscript", "template"}, true, false));
	std::string scope = cleaned.text;
	if (const auto start = notion_content(cleaned); start != kNone) {
		const auto open = cleaned.text.rfind('<', start);
		scope = open == kNone ? lapilli::text::js_slice(cleaned.text, -1) : cleaned.text.substr(open);
	} else if (const auto body = find_section(cleaned, {"body"}, true, true)) {
		scope = cleaned.slice(body->start, body->end);
	}
	return {raw, tidy(decode_entities(strip_tags(break_lines(scope))))};
}

bool is_bot_challenge(const std::string& title) {
	const auto lower = ascii_lower(js_trim(title));
	return lower.starts_with("just a moment") || lower.starts_with("attention required") || lower.starts_with("しばらくお待ちください");
}

bool is_sharing_viewer(const std::string& host) {
	static constexpr std::array<std::string_view, 4> kHosts = {"onedrive.live.com", "drive.google.com", "docs.google.com", "1drv.ms"};
	return std::find(kHosts.begin(), kHosts.end(), host) != kHosts.end() || host.ends_with(".sharepoint.com");
}

struct TempDir {
	std::filesystem::path path = std::filesystem::temp_directory_path() / ("cc-discussion-document-" + lapilli::crypto::random_hex(12));
	TempDir() {
		if (!std::filesystem::create_directory(path)) throw std::runtime_error("the document directory could not be created");
		std::filesystem::permissions(path, std::filesystem::perms::owner_all);
	}
	~TempDir() {
		std::error_code ignored;
		std::filesystem::remove_all(path, ignored);
	}
	TempDir(const TempDir&) = delete;
	TempDir& operator=(const TempDir&) = delete;
};

std::string extract_binary(DocumentType type, const std::string& bytes, std::chrono::milliseconds left, const std::atomic<bool>* cancel) {
	const std::string_view signature = type == DocumentType::pdf ? std::string_view("%PDF-") : std::string_view("PK\x03\x04");
	if (!bytes.starts_with(signature)) throw LinkUnavailable("文書形式を確認できませんでした");
	const TempDir dir;
	const auto file = dir.path / (type == DocumentType::pdf ? "document.pdf" : type == DocumentType::docx ? "document.docx" : type == DocumentType::xlsx ? "document.xlsx" : "document.pptx");
	lapilli::fs::write_file(file, bytes);
	const auto place = dir.path.string();
	lapilli::process::Spec spec;
	if (type == DocumentType::pdf) spec.argv = {"pdftotext", "-enc", "UTF-8", file.string(), "-"};
	else spec.argv = {"tika", "--text", file.string()};
	spec.cwd = dir.path;
	//秘密を渡さないように、要る変数だけを渡す
	spec.env_mode = lapilli::process::EnvMode::replace;
	const auto environment = lapilli::process::current_environment();
	for (const char* name : {"PATH", "SystemRoot", "JAVA_HOME"}) {
		if (const auto value = lapilli::process::env_get(environment, name)) spec.env.emplace_back(name, *value);
	}
	spec.env.emplace_back("JAVA_TOOL_OPTIONS", "-Xmx256m");
	for (const char* name : {"TMP", "TEMP", "TMPDIR"}) spec.env.emplace_back(name, place);
	spec.timeout = left;
	spec.max_stdout = 256u << 10;
	spec.max_stderr = 256u << 10;
	const auto result = lapilli::process::run(spec, cancel);
	if (result.spawn_error && result.spawn_error->kind == lapilli::process::SpawnErrorKind::not_found) throw LinkUnavailable("この実行環境に文書の文字抽出ツールがありません");
	if (!result.ok()) throw std::runtime_error("the document could not be read");
	return lapilli::text::sanitize_utf8(result.out);
}

} // namespace

std::optional<DocumentType> document_type(const std::optional<std::string>& content_type) {
	if (!content_type) return std::nullopt;
	const auto mime = ascii_lower(js_trim(content_type->substr(0, content_type->find(';'))));
	const std::string office = "application/vnd.openxmlformats-officedocument.";
	if (mime == "text/html" || mime == "application/xhtml+xml") return DocumentType::html;
	if (mime == "text/plain" || mime == "text/markdown" || mime == "text/csv") return DocumentType::text;
	if (mime == "application/pdf") return DocumentType::pdf;
	if (mime == office + "wordprocessingml.document") return DocumentType::docx;
	if (mime == office + "spreadsheetml.sheet") return DocumentType::xlsx;
	if (mime == office + "presentationml.presentation") return DocumentType::pptx;
	return std::nullopt;
}

std::string html_title(const std::string& source) { return read_page(lapilli::text::sanitize_utf8(source)).title; }

std::string extract_html(const std::string& source, const lapilli::url::Url& url) {
	const Html html(source);
	if (has_password_input(html)) throw LinkUnavailable("認証または共有権限が必要です");
	const Html cleaned(remove_sections(html, {"nav", "footer", "aside"}, false, true));
	const auto section = find_section(cleaned, {"main", "article"}, false, false);
	const auto article = section ? cleaned.slice(section->content_start, section->content_end) : std::string();
	if (article.empty() && is_sharing_viewer(ascii_lower(url.hostname))) throw LinkUnavailable("共有ページから文書を確認できません。認証や共有権限が必要な場合があります");
	const auto page = read_page(section ? article : cleaned.text);
	if (is_bot_challenge(page.title)) throw LinkUnavailable("サイトのアクセス確認画面が表示されました");
	return page.text;
}

std::string extract_text(DocumentType type, const std::string& bytes, const lapilli::url::Url& url, std::chrono::milliseconds left, const std::atomic<bool>* cancel) {
	if (type == DocumentType::text) return lapilli::text::sanitize_utf8(bytes);
	if (type == DocumentType::html) return extract_html(lapilli::text::sanitize_utf8(bytes), url);
	return extract_binary(type, bytes, left, cancel);
}

} // namespace concordia::discussion
