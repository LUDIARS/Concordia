// Domain: org-dictionary
// スキルのカタログの走査と frontmatter の読み取り。説明は skills.hpp。
#include "dictionary/skills.hpp"
#include "shared/number_text.hpp"
#include "taskflow/collation.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <tuple>

namespace concordia::dictionary {

namespace {

namespace fs = std::filesystem;
namespace text = lapilli::text;

constexpr std::size_t kMaxName = 64;
constexpr std::size_t kMaxDescription = 400;
constexpr std::size_t kMaxBody = 24000;

std::string clip(const std::string& value, std::size_t max) {
	return text::js_length(value) > max ? text::js_slice(value, 0, static_cast<long long>(max) - 1) + "…" : value;
}

bool is_blank(std::string_view line) { return text::js_trim(line).empty(); }
std::size_t indent_of(std::string_view line) { return std::min(line.find_first_not_of(' '), line.size()); }

// ---- YAML のうち、一番上の段の「鍵: 値」 ----
// 欲しいのは name と description だけなので、下の段の中身と配列は読まない。一番上の段が YAML として正しくなければ、
// TS 版 (js-yaml が投げる) と同じく frontmatter 全体を捨てる。

struct Broken {};

struct Reader {
	std::vector<std::string> lines;
	std::size_t row = 0;

	//続きの行 (空の行か、字下げのある行) か
	[[nodiscard]] bool continues(std::size_t at) const { return at < lines.size() && (is_blank(lines[at]) || indent_of(lines[at]) > 0); }

	//| と > 。字下げを落として並べる (> は改行を空白にする)
	std::string block(bool folded) {
		std::string out;
		std::size_t indent = 0;
		for (; continues(row); ++row) {
			const auto& line = lines[row];
			if (indent == 0 && !is_blank(line)) indent = indent_of(line);
			out += (out.empty() ? "" : folded ? " " : "\n") + (line.size() > indent ? line.substr(indent) : std::string());
		}
		return out;
	}

	//引用符で囲んだ値。閉じるまで続きの行を空白でつなぐ
	std::string quoted(std::string rest) {
		const char quote = rest[0];
		std::string out;
		std::size_t at = 1;
		for (;;) {
			if (at >= rest.size()) {
				if (!continues(row)) throw Broken{};
				rest = " " + text::js_trim(lines[row++]);
				at = 0;
				continue;
			}
			const char c = rest[at++];
			if (c == quote) {
				if (quote == '\'' && at < rest.size() && rest[at] == '\'') {
					out += '\'';
					++at;
					continue;
				}
				const auto tail = text::js_trim(rest.substr(at));
				if (!tail.empty() && tail[0] != '#') throw Broken{};
				return out;
			}
			if (quote != '"' || c != '\\') {
				out += c;
				continue;
			}
			if (at >= rest.size()) continue;	//行の終わりの \ はつなぐだけ
			const char escaped = rest[at++];
			switch (escaped) {
			case 'n': out += '\n'; break;
			case 't': out += '\t'; break;
			case 'r': out += '\r'; break;
			case '"': case '\\': case '/': case ' ': out += escaped; break;
			case 'u': case 'x': {
				const std::size_t digits = escaped == 'u' ? 4 : 2;
				const auto hex = rest.substr(std::min(at, rest.size()), digits);
				if (hex.size() != digits || hex.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) throw Broken{};
				out += text::to_utf8(std::u16string(1, static_cast<char16_t>(shared::require_integer<unsigned long>(hex, 16))));
				at += digits;
				break;
			}
			default: throw Broken{};
			}
		}
	}

	//囲みの無い値。続きの行を空白でつなぐ
	std::string plain(std::string rest) {
		std::string out;
		for (;;) {
			const auto comment = rest.starts_with("#") ? 0 : rest.find(" #");
			const auto part = text::js_trim(rest.substr(0, comment));
			if (part.find(": ") != std::string::npos || part.ends_with(":")) throw Broken{};	//値の中に鍵がある
			out += (out.empty() || part.empty() ? "" : " ") + part;
			if (comment != std::string::npos || !continues(row)) return out;
			rest = text::js_trim(lines[row++]);
		}
	}
};

bool is_plain_string(const std::string& value) {
	static const std::set<std::string> kOther = {"", "~", "null", "Null", "NULL", "true", "True", "TRUE", "false", "False", "FALSE", ".nan", ".NaN", ".NAN"};
	if (kOther.contains(value)) return false;
	//数・日付に見える物は文字列ではない (数字と記号だけの値)
	return value.find_first_not_of("0123456789+-._:eETtZz ") != std::string::npos || value.find_first_of("0123456789") == std::string::npos;
}

//一番上の段の、文字列の値だけ。正しくなければ nullopt
std::optional<std::vector<std::pair<std::string, std::string>>> top_strings(const std::string& source) {
	std::vector<std::pair<std::string, std::string>> out;
	std::set<std::string> seen;
	Reader reader;
	for (auto& line : text::split(source, '\n')) {
		if (line.ends_with('\r')) line.pop_back();
		reader.lines.push_back(std::move(line));
	}
	try {
		while (reader.row < reader.lines.size()) {
			const auto line = reader.lines[reader.row++];
			if (is_blank(line) || text::js_trim(line)[0] == '#') continue;
			const auto colon = line.find(':');
			if (indent_of(line) > 0 || line[0] == '-' || line[0] == '\t' || colon == std::string::npos || colon == 0 ||
				(colon + 1 < line.size() && line[colon + 1] != ' ')) throw Broken{};
			auto key = text::js_trim(line.substr(0, colon));
			if (key.size() >= 2 && (key[0] == '"' || key[0] == '\'') && key.back() == key[0]) key = key.substr(1, key.size() - 2);
			if (!seen.insert(key).second) throw Broken{};
			const auto rest = text::js_trim(line.substr(colon + 1));
			const char first = rest.empty() ? '\0' : rest[0];
			if (first == '|' || first == '>') {
				out.emplace_back(key, reader.block(first == '>'));
			} else if (first == '"' || first == '\'') {
				out.emplace_back(key, reader.quoted(rest));
			} else if (first == '\0' || first == '#' || first == '[' || first == '{' || first == '&' || first == '!') {
				//下の段・配列・空。鍵の列にそのまま並ぶ「- 」も下の段
				while (reader.continues(reader.row) || (reader.row < reader.lines.size() && reader.lines[reader.row].starts_with("- "))) ++reader.row;
			} else if (std::string_view("@`%,]}*").find(first) != std::string_view::npos || rest.starts_with("- ") || rest.starts_with("? ")) {
				throw Broken{};
			} else if (auto value = reader.plain(rest); is_plain_string(value)) {
				out.emplace_back(key, std::move(value));
			}
		}
	} catch (const Broken&) {
		return std::nullopt;
	}
	return out;
}

struct Split {
	std::optional<std::string> front;
	std::string body;
};
Split split_document(std::string_view raw) {
	if (raw.starts_with("\xEF\xBB\xBF")) raw.remove_prefix(3);
	const auto end = raw.starts_with("---\n") || raw.starts_with("---\r\n") ? raw.find("\n---", 4) : std::string_view::npos;
	if (end == std::string_view::npos) return {std::nullopt, std::string(raw)};
	const auto after = raw.find('\n', end + 1);
	return {std::string(raw.substr(4, end - 4)), after == std::string_view::npos ? std::string() : std::string(raw.substr(after + 1))};
}

//先頭の 1 文。全角の終止符はそこで、半角は空白か終わりが続くときだけ切る
std::string first_sentence(const std::string& value) {
	std::string flat;
	for (std::size_t at = 0; at < value.size();) {
		//空白の並びを 1 つに (js_trim が落とす字を空白とみなす)
		const auto lead = static_cast<unsigned char>(value[at]);
		const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
		const auto letter = value.substr(at, length);
		if (!text::js_trim(letter).empty()) flat += letter;
		else if (!flat.empty() && flat.back() != ' ') flat += ' ';
		at += length;
	}
	if (flat.ends_with(' ')) flat.pop_back();
	std::size_t cut = std::string::npos;
	for (std::string_view stop : {"。", "．", "！", "？"}) {
		if (const auto found = flat.find(stop); found != std::string::npos) cut = std::min(cut, found + stop.size());
	}
	if (cut != std::string::npos) return flat.substr(0, cut);
	for (std::size_t at = flat.find_first_of(".!?"); at != std::string::npos; at = flat.find_first_of(".!?", at + 1)) {
		if (at + 1 == flat.size() || flat[at + 1] == ' ') return flat.substr(0, at + 1);
	}
	return flat;
}

//先頭の見出し。無ければ最初の行
std::string first_heading(const std::string& body) {
	std::string first;
	for (const auto& line : text::split(body, '\n')) {
		const auto trimmed = text::js_trim(line);
		if (first.empty()) first = trimmed;
		const auto marks = std::min(trimmed.find_first_not_of('#'), trimmed.size());
		const auto title = text::js_trim(trimmed.substr(marks));
		if (indent_of(line) <= 3 && marks >= 1 && marks <= 6 && !title.empty() && text::js_trim(trimmed.substr(marks, 1)).empty()) return title;
	}
	return first;
}

std::string utf8(const fs::path& path) {
	const auto name = path.u8string();
	return {name.begin(), name.end()};
}

bool is_inside(const fs::path& root, const fs::path& target) {
	const auto [end, unused] = std::mismatch(root.begin(), root.end(), target.begin(), target.end());
	return end == root.end();
}

struct Scan {
	std::vector<Json> entries;
	Json notes = Json::array();
	std::set<std::pair<std::string, std::string>> seen;

	void root(const fs::path& dir, const std::string& source) {
		std::error_code error;
		const auto real_root = fs::canonical(dir, error);
		if (error) return;	//置いていない環境は正常
		std::vector<fs::directory_entry> found;
		for (fs::directory_iterator it(dir, error), end; !error && it != end; it.increment(error)) found.push_back(*it);
		std::sort(found.begin(), found.end());
		for (const auto& entry : found) {
			std::error_code ignored;
			const auto file_name = utf8(entry.path().filename());
			const bool command = source == "commands";
			//TS 版の Dirent と同じく、リンク自体は辿らない
			if (entry.is_symlink(ignored) || !(command ? entry.is_regular_file(ignored) : entry.is_directory(ignored))) continue;
			if (command && !text::ascii_lower(file_name).ends_with(".md")) continue;
			const auto name = command ? file_name.substr(0, file_name.size() - 3) : file_name;
			if (!is_safe_skill_name(name)) {
				notes.push_back("unsafe skill name skipped: " + source + "/" + file_name);
				continue;
			}
			const auto path = fs::canonical(command ? entry.path() : entry.path() / "SKILL.md", error);
			if (error) {
				error.clear();	//SKILL.md の無いフォルダは対象外
				continue;
			}
			if (!is_inside(real_root, path)) {
				notes.push_back("skill symlink escaped its root: " + source + "/" + file_name);
				continue;
			}
			std::ifstream in(path, std::ios::binary);
			std::stringstream content;
			if (!in || !(content << in.rdbuf())) continue;
			const auto parsed = parse_skill_document(text::sanitize_utf8(content.str()), name);
			if (!seen.emplace(parsed.name, source).second) continue;
			entries.push_back(Json{{"name", parsed.name}, {"description", parsed.description}, {"path", utf8(path)}, {"source", source}, {"rwf", parsed.rwf}});
		}
	}
};

int source_order(const Json& entry) { return entry.at("source") == "skills" ? 0 : entry.at("source") == "commands" ? 1 : 2; }

} // namespace

SkillDocument parse_skill_document(std::string_view raw, const std::string& fallback_name) {
	const auto document = split_document(raw);
	SkillDocument out{fallback_name, {}};
	if (const auto strings = document.front ? top_strings(*document.front) : std::nullopt) {
		out.rwf = parse_skill_bindings(*document.front);
		for (const auto& [key, value] : *strings) {
			if (key == "name" && !is_blank(value)) out.name = text::js_trim(value);
			if (key == "description") out.description = first_sentence(value);
		}
	}
	if (out.description.empty()) out.description = first_heading(document.body);
	return {clip(out.name, kMaxName), clip(out.description, kMaxDescription), std::move(out.rwf)};
}

bool is_safe_skill_name(const std::string& name) {
	return !name.empty() && text::js_length(name) <= kMaxName && name[0] != '.' && name.find("..") == std::string::npos && name.find_first_of("/\\") == std::string::npos;
}

std::optional<Json> SkillCatalog::find(const std::string& name) const {
	const auto skills = current().at("skills");
	const auto it = std::find_if(skills.begin(), skills.end(), [&name](const Json& entry) { return entry.at("name") == Json(name); });
	return it == skills.end() ? std::nullopt : std::optional(*it);
}

std::optional<std::string> SkillCatalog::read_body(const Json& entry) {
	const auto name = entry.at("path").get<std::string>();
	const fs::path path(std::u8string(name.begin(), name.end()));
	std::error_code error;
	//走査の後で外を指すリンクに差し替わっていたら読まない
	if (const auto real = fs::canonical(path, error); error || real != path) return std::nullopt;
	std::ifstream in(path, std::ios::binary);
	std::stringstream content;
	if (!in || !(content << in.rdbuf())) return std::nullopt;
	return clip(text::js_trim(split_document(text::sanitize_utf8(content.str())).body), kMaxBody);
}

Json SkillCatalog::current() const {
	const std::lock_guard lock(mutex_);
	return last_;
}

Json SkillCatalog::refresh() {
	const auto roots = roots_();
	Scan scan;
	const auto path_of = [](const std::string& value) { return fs::path(std::u8string(value.begin(), value.end())); };
	if (const auto workspace = text::js_trim(roots.workspace); !workspace.empty()) {
		scan.root(path_of(workspace) / ".claude" / "skills", "skills");
		scan.root(path_of(workspace) / ".claude" / "commands", "commands");
	}
	if (!roots.home.empty()) scan.root(path_of(roots.home) / ".claude" / "skills", "user");
	std::stable_sort(scan.entries.begin(), scan.entries.end(), [](const Json& a, const Json& b) {
		const auto order = taskflow::locale_compare(a.at("name").get_ref<const std::string&>(), b.at("name").get_ref<const std::string&>());
		return order != 0 ? order < 0 : source_order(a) < source_order(b);
	});
	const std::lock_guard lock(mutex_);
	last_ = Json{{"skills", Json(scan.entries)}, {"scanned_at", now_ms_()}, {"notes", std::move(scan.notes)}};
	return last_;
}

} // namespace concordia::dictionary
