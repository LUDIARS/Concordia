// Domain: knowledge-search
// @spec Slack のナレッジ検索
#include "knowledge_search/rank.hpp"

#include "desk/policy.hpp"
#include "shared/unicode.hpp"
#include "taskflow/collation.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace concordia::knowledge_search {

using desk::is_js_space;
using lapilli::text::js_length;
using lapilli::text::js_slice;
using lapilli::text::js_trim;

namespace {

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

} // namespace concordia::knowledge_search
