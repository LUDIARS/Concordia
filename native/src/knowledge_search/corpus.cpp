// Domain: knowledge-search
#include "knowledge_search/corpus.hpp"

#include "desk/policy.hpp"
#include "shared/unicode.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <map>

namespace concordia::knowledge_search {

using lapilli::text::js_length;
using lapilli::text::js_slice;
using lapilli::text::js_trim;

namespace {

constexpr long long kBodyMax = 12'000;	//文書あたり (UTF-16)

std::string text_at(const Json& row, const char* column) { return org::text_of(row, column).value_or(""); }

const Json* object_at(const Json& value, const char* key) {
	if (!value.is_object()) return nullptr;
	const auto found = value.find(key);
	return found == value.end() ? nullptr : &*found;
}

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
			while (at < text.size() && desk::is_js_space(text[at])) ++at;
			if (at > line + 1) return js_trim(shared::from_code_points(std::u32string_view(text).substr(at, std::min(text.find_first_of(U"\n\r\u2028\u2029", at), text.size()) - at)));
		}
		line = line_end + 1;
	}
	return {};
}

CorpusDoc make_doc(std::string source, std::string key, std::string title, std::optional<std::string> url, const std::string& body, std::optional<OkfTags> okf) {
	CorpusDoc out;
	out.source = std::move(source);
	out.doc = {std::move(key), std::move(title), std::move(url), js_slice(body, 0, kBodyMax), {}};
	out.body_hash = lapilli::crypto::sha256_hex(out.doc.body).substr(0, 32);
	out.set_okf(std::move(okf));
	return out;
}

void add_flow(org::Tx& tx, std::vector<CorpusDoc>& out) {
	if (!tx.has_table("knowledge_flow_documents") || !tx.has_table("knowledge_flow_articles")) return;
	const bool jobs = tx.has_table("knowledge_flow_jobs");
	for (const auto& row : tx.query(std::string("SELECT d.article_id, d.kind, d.markdown, a.url") + (jobs ? ", j.report" : ", NULL AS report") +
				" FROM knowledge_flow_documents d JOIN knowledge_flow_articles a ON a.id = d.article_id" +
				(jobs ? " LEFT JOIN knowledge_flow_jobs j ON j.article_id = d.article_id" : "") + " ORDER BY d.article_id, d.kind", {}, {"article_id"})) {
		const auto id = std::to_string(row.at("article_id").get<std::int64_t>());
		const auto kind = text_at(row, "kind");
		const auto markdown = text_at(row, "markdown");
		const auto report = lapilli::json::try_parse(org::text_of(row, "report").value_or("null"));
		const auto* evaluation = report ? object_at(*report, "evaluation") : nullptr;
		OkfTags tags;
		tags.type = kind == "skill" ? "setup" : "article";
		if (evaluation) tags.tags = string_list(object_at(*evaluation, "tags"));
		if (evaluation && evaluation->is_object()) tags.domain = org::text_of(*evaluation, "category");
		if (tags.domain && !tags.domain->empty()) tags.tags.push_back(*tags.domain);
		const auto heading = first_heading(markdown);
		tags.title = heading.empty() ? "記事 #" + id : heading;
		auto title = tags.title;
		out.push_back(make_doc("knowledge-flow", "knowledge-flow:" + id + ":" + kind, std::move(title), org::text_of(row, "url"), markdown, make_okf_tags(std::move(tags))));
	}
}

void add_notion(org::Tx& tx, const std::vector<std::string>* roots, std::vector<CorpusDoc>& out) {
	if ((roots && roots->empty()) || !tx.has_table("notion_map_pages")) return;
	const bool chunks = roots && tx.has_table("chat_knowledge_chunks");
	const auto rows = roots
		? tx.query("SELECT page_id, title, url, path, summary, keywords FROM notion_map_pages WHERE root_id IN (SELECT value FROM json_each(?)) ORDER BY page_id", {lapilli::json::stringify(Json(*roots))})
		: tx.query("SELECT page_id, title, url, path, summary, keywords FROM notion_map_pages ORDER BY page_id");
	for (const auto& row : rows) {
		const auto key = "notion:" + text_at(row, "page_id");
		const auto parsed = lapilli::json::try_parse(org::text_of(row, "keywords").value_or("[]"));
		const auto keywords = string_list(parsed ? &*parsed : nullptr);
		std::string body;
		if (roots) {
			if (chunks) {
				for (const auto& chunk : tx.query("SELECT body FROM chat_knowledge_chunks WHERE source_kind = 'notion' AND doc_key = ? ORDER BY seq", {key})) {
					if (!body.empty()) body += "\n";
					body += text_at(chunk, "body");
					if (js_length(body) >= static_cast<std::size_t>(kBodyMax)) break;
				}
			}
			body = js_trim(body);
			if (body.empty()) body = text_at(row, "summary");
		} else {
			std::vector<std::string> parts{text_at(row, "path"), text_at(row, "summary"), lapilli::text::js_join(keywords, " ")};
			std::erase(parts, "");
			body = lapilli::text::js_join(parts, "\n");
		}
		const auto title = text_at(row, "title");
		auto tags = keywords.empty() ? std::nullopt : std::optional(make_okf_tags({"note", title, std::nullopt, keywords, {}}));
		out.push_back(make_doc("notion", key, title, org::text_of(row, "url"), body, std::move(tags)));
	}
}

void add_chunks(org::Tx& tx, std::vector<CorpusDoc>& out) {
	if (!tx.has_table("chat_knowledge_chunks")) return;
	struct Parts {
		std::string key;
		std::string title;
		std::optional<std::string> url;
		std::string body;
		std::size_t size = 0;	//断片の長さの合計 (つなぎの改行は数えない)
	};
	std::vector<Parts> docs;	//並びは doc_key の順なので、同じ文書は続いている
	for (const auto& row : tx.query("SELECT doc_key, seq, title, url, body FROM chat_knowledge_chunks WHERE source_kind <> 'notion' ORDER BY doc_key, seq", {}, {"seq"})) {
		const auto key = text_at(row, "doc_key");
		const bool first = docs.empty() || docs.back().key != key;
		if (first) docs.push_back({key, text_at(row, "title"), org::text_of(row, "url"), {}, 0});
		auto& doc = docs.back();
		if (doc.size >= static_cast<std::size_t>(kBodyMax)) continue;
		const auto body = text_at(row, "body");
		doc.body += (first ? "" : "\n") + body;
		doc.size += js_length(body);
	}
	for (auto& doc : docs) out.push_back(make_doc("ludiars", "ludiars:" + doc.key, std::move(doc.title), std::move(doc.url), doc.body, std::nullopt));
}

} // namespace

void CorpusDoc::set_okf(std::optional<OkfTags> tags) {
	okf = std::move(tags);
	doc.tags = okf ? okf->tags : std::vector<std::string>();
}

std::vector<CorpusDoc> load_corpus(org::Tx& tx) {
	std::vector<CorpusDoc> out;
	add_flow(tx, out);
	add_notion(tx, nullptr, out);
	add_chunks(tx, out);
	return out;
}

std::vector<CorpusDoc> load_corpus(org::Tx& tx, const CorpusScope& scope) {
	std::vector<CorpusDoc> out;
	if (scope.knowledge_flow) add_flow(tx, out);
	add_notion(tx, &scope.notion_root_ids, out);
	return out;
}

} // namespace concordia::knowledge_search
