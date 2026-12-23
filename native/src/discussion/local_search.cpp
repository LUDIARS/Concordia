#include "discussion/local_search.hpp"

#include "shared/unicode.hpp"
#include "taskflow/collation.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace concordia::discussion {

using lapilli::text::js_length;
using lapilli::text::js_slice;
using lapilli::text::js_trim;

namespace {

constexpr long long kBodyMax = 12'000;	//文書あたり (UTF-16)
constexpr std::size_t kMaxDocs = 3;
constexpr std::size_t kMaxBytes = 24'000;
constexpr std::size_t kMaxTags = 7;
constexpr double kTagWeight = 3;

bool ascii_word(char32_t c) { return (c >= U'a' && c <= U'z') || (c >= U'0' && c <= U'9'); }

//初めて出た順の集合
struct Ordered {
	std::vector<std::string> items;
	std::set<std::string> known;
	void add(std::string item) {
		if (known.insert(item).second) items.push_back(std::move(item));
	}
	[[nodiscard]] bool has(const std::string& item) const { return known.contains(item); }
};

Ordered terms_of(const std::string& text) {
	Ordered out;
	const auto lower = shared::to_code_points(shared::unicode_lower(shared::nfkc(text)));
	//[a-z0-9][a-z0-9_-]+
	for (std::size_t at = 0; at < lower.size();) {
		if (!ascii_word(lower[at])) {
			++at;
			continue;
		}
		auto end = at + 1;
		while (end < lower.size() && (ascii_word(lower[end]) || lower[end] == U'_' || lower[end] == U'-')) ++end;
		if (end - at >= 2) out.add("w:" + shared::from_code_points(std::u32string_view(lower).substr(at, end - at)));
		at = end;
	}
	//空白・約物・記号・英数字で区切った残りを 2 文字ずつ
	const auto splits = [](char32_t c) { return is_js_space(c) || ascii_word(c) || shared::is_punctuation_or_symbol(c); };
	for (std::size_t at = 0; at + 1 < lower.size(); ++at) {
		if (!splits(lower[at]) && !splits(lower[at + 1])) out.add("b:" + shared::from_code_points(std::u32string_view(lower).substr(at, 2)));
	}
	return out;
}

double idf(std::size_t total, std::size_t count) { return std::log(1 + static_cast<double>(total) / static_cast<double>(std::max<std::size_t>(1, count))); }

std::set<std::string> query_tags(const std::string& query) {
	std::set<std::string> out;
	const auto add = [&](const std::string& text) {
		if (auto tag = normalize_tag(text)) out.insert(std::move(*tag));
	};
	add(query);
	std::u32string part;
	const auto flush = [&] {
		add(shared::from_code_points(part));
		part.clear();
	};
	for (const auto c : shared::to_code_points(query)) {
		if (is_js_space(c) || c == U'、' || c == U',' || c == U'，' || c == U'/' || c == U'・') flush();
		else part += c;
	}
	flush();
	return out;
}

std::vector<std::string> unique_tags(const std::vector<std::string>& values) {
	std::vector<std::string> out;
	for (const auto& value : values) {
		if (auto tag = normalize_tag(value); tag && std::find(out.begin(), out.end(), *tag) == out.end()) out.push_back(std::move(*tag));
		if (out.size() >= kMaxTags) break;
	}
	return out;
}

std::string text_at(const Json& row, const char* column) { return org::text_of(row, column).value_or(""); }

//JSON の文字列の並び。壊れていれば空
std::vector<std::string> string_list(const Json* value) {
	std::vector<std::string> out;
	if (!value || !value->is_array()) return out;
	for (const auto& item : *value) {
		if (item.is_string()) out.push_back(item.get<std::string>());
	}
	return out;
}

//最初の「# 見出し」 (^#\s+(.+)$)。# の後ろが空なら、次の行の文を取る
std::string first_heading(const std::string& markdown) {
	const auto text = shared::to_code_points(markdown);
	for (std::size_t line = 0; line < text.size();) {
		const auto line_end = std::min(text.find(U'\n', line), text.size());
		if (text[line] == U'#') {
			auto at = line + 1;
			while (at < text.size() && is_js_space(text[at])) ++at;
			if (at > line + 1) return js_trim(shared::from_code_points(std::u32string_view(text).substr(at, std::min(text.find_first_of(U"\n\r\u2028\u2029", at), text.size()) - at)));
		}
		line = line_end + 1;
	}
	return {};
}

std::vector<SearchDoc> flow_docs(org::Tx& tx) {
	std::vector<SearchDoc> out;
	if (!tx.has_table("knowledge_flow_documents") || !tx.has_table("knowledge_flow_articles")) return out;
	const bool jobs = tx.has_table("knowledge_flow_jobs");
	for (const auto& row : tx.query(std::string("SELECT d.article_id, d.kind, d.markdown, a.url") + (jobs ? ", j.report" : ", NULL AS report") +
				" FROM knowledge_flow_documents d JOIN knowledge_flow_articles a ON a.id = d.article_id" +
				(jobs ? " LEFT JOIN knowledge_flow_jobs j ON j.article_id = d.article_id" : "") + " ORDER BY d.article_id, d.kind")) {
		const auto id = std::to_string(row.at("article_id").get<std::int64_t>());
		const auto markdown = text_at(row, "markdown");
		const auto report = lapilli::json::try_parse(org::text_of(row, "report").value_or("null"));
		const auto* evaluation = report ? member(*report, "evaluation") : nullptr;
		auto tags = evaluation ? string_list(member(*evaluation, "tags")) : std::vector<std::string>();
		const auto* category = evaluation ? member(*evaluation, "category") : nullptr;
		if (category && category->is_string() && !category->get_ref<const std::string&>().empty()) tags.push_back(category->get<std::string>());
		const auto heading = first_heading(markdown);
		out.push_back({"knowledge-flow:" + id + ":" + text_at(row, "kind"), heading.empty() ? "記事 #" + id : heading, org::text_of(row, "url"), js_slice(markdown, 0, kBodyMax), unique_tags(tags)});
	}
	return out;
}

std::vector<SearchDoc> notion_docs(org::Tx& tx, const std::vector<std::string>& roots) {
	std::vector<SearchDoc> out;
	if (roots.empty() || !tx.has_table("notion_map_pages")) return out;
	const bool chunks = tx.has_table("chat_knowledge_chunks");
	for (const auto& row : tx.query("SELECT page_id, title, url, summary, keywords FROM notion_map_pages WHERE root_id IN (SELECT value FROM json_each(?)) ORDER BY page_id",
			 {lapilli::json::stringify(Json(roots))})) {
		const auto key = "notion:" + text_at(row, "page_id");
		std::string cached;
		if (chunks) {
			for (const auto& chunk : tx.query("SELECT body FROM chat_knowledge_chunks WHERE source_kind = 'notion' AND doc_key = ? ORDER BY seq", {key})) {
				if (!cached.empty()) cached += "\n";
				cached += text_at(chunk, "body");
				if (js_length(cached) >= static_cast<std::size_t>(kBodyMax)) break;
			}
		}
		auto body = js_trim(cached);
		if (body.empty()) body = text_at(row, "summary");
		const auto keywords = lapilli::json::try_parse(org::text_of(row, "keywords").value_or("[]"));
		out.push_back({key, text_at(row, "title"), org::text_of(row, "url"), js_slice(body, 0, kBodyMax), unique_tags(string_list(keywords ? &*keywords : nullptr))});
	}
	return out;
}

} // namespace

std::vector<std::string> knowledge_terms(const std::string& text) { return terms_of(text).items; }

std::optional<std::string> normalize_tag(const std::string& raw) {
	auto text = js_trim(shared::nfkc(raw));
	text.erase(0, std::min(text.find_first_not_of('#'), text.size()));
	std::u32string out;
	bool space = false;
	for (const auto c : shared::to_code_points(shared::unicode_lower(text))) {
		if (is_js_space(c)) {
			if (!space) out += U'-';
			space = true;
			continue;
		}
		space = false;
		out += c;
	}
	auto tag = js_slice(shared::from_code_points(out), 0, 40);
	if (tag.empty()) return std::nullopt;
	return tag;
}

std::vector<std::size_t> rank_documents(const std::string& query, const std::vector<SearchDoc>& docs, std::size_t limit, std::size_t max_bytes) {
	std::vector<std::size_t> out;
	if (js_trim(query).empty() || docs.empty()) return out;
	const auto wanted = terms_of(query);
	const auto wanted_tags = query_tags(query);
	const auto lower = shared::unicode_lower(shared::nfkc(query));
	struct Terms {
		Ordered title;
		Ordered body;
	};
	std::vector<Terms> terms;
	std::map<std::string, std::size_t> term_count;
	std::map<std::string, std::size_t> tag_count;
	for (const auto& doc : docs) {
		terms.push_back({terms_of(doc.title), terms_of(doc.body)});
		for (const auto& term : wanted.items) {
			if (terms.back().title.has(term) || terms.back().body.has(term)) ++term_count[term];
		}
		for (const auto& tag : doc.tags) ++tag_count[tag];
	}
	struct Scored {
		std::size_t at;
		double score;
	};
	std::vector<Scored> scored;
	for (std::size_t i = 0; i < docs.size(); ++i) {
		double score = 0;
		std::size_t tags = 0;
		for (const auto& tag : docs[i].tags) {
			if (!wanted_tags.contains(tag) && (js_length(tag) < 2 || lower.find(tag) == std::string::npos)) continue;
			++tags;
			score += kTagWeight * idf(docs.size(), tag_count[tag]);
		}
		std::vector<std::string> hits;
		for (const auto& term : wanted.items) {
			const bool in_title = terms[i].title.has(term);
			if (!in_title && !terms[i].body.has(term)) continue;
			hits.push_back(term);
			score += (in_title ? 2 : 1) * idf(docs.size(), term_count[term]);
		}
		const bool weak = tags == 0 && (hits.empty() || (hits.size() == 1 && !hits[0].starts_with("w:")));
		if (!weak && score > 0) scored.push_back({i, score});
	}
	std::stable_sort(scored.begin(), scored.end(), [&](const Scored& a, const Scored& b) {
		if (a.score != b.score) return a.score > b.score;
		return taskflow::locale_compare(docs[a.at].key, docs[b.at].key) < 0;
	});
	std::size_t bytes = 0;
	for (const auto& item : scored) {
		if (out.size() >= limit) break;
		const auto size = docs[item.at].body.size();
		if (!out.empty() && bytes + size > max_bytes) continue;
		out.push_back(item.at);
		bytes += size;
	}
	return out;
}

std::vector<Material> read_local_material(org::Store& store, const std::string& question, const Sources& sources) {
	auto docs = store.read([&](org::Tx& tx) {
		auto found = sources.include_knowledge_flow ? flow_docs(tx) : std::vector<SearchDoc>();
		for (auto& doc : notion_docs(tx, sources.local_notion_root_page_ids)) found.push_back(std::move(doc));
		return found;
	});
	std::erase_if(docs, [](const SearchDoc& doc) { return js_trim(doc.title).empty() || js_trim(doc.body).empty(); });
	std::vector<Material> out;
	for (const auto i : rank_documents(question, docs, kMaxDocs, kMaxBytes)) {
		out.push_back({"cache:" + docs[i].key, js_slice(js_trim(docs[i].title), 0, 100), docs[i].body, docs[i].url});
	}
	return out;
}

} // namespace concordia::discussion
