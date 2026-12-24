// Domain: team-discussion-conversation
#include "discussion/local_search.hpp"

#include "knowledge_search/corpus.hpp"

#include <lapilli/text.hpp>

namespace concordia::discussion {

using lapilli::text::js_slice;
using lapilli::text::js_trim;

namespace {

constexpr std::size_t kMaxDocs = 3;
constexpr std::size_t kMaxBytes = 24'000;

} // namespace

std::vector<Material> read_local_material(org::Store& store, const std::string& question, const Sources& sources) {
	std::vector<SearchDoc> docs;
	for (auto& found : store.read([&](org::Tx& tx) { return knowledge_search::load_corpus(tx, {sources.local_notion_root_page_ids, sources.include_knowledge_flow}); })) {
		if (!js_trim(found.doc.title).empty() && !js_trim(found.doc.body).empty()) docs.push_back(std::move(found.doc));
	}
	std::vector<Material> out;
	for (const auto i : rank_documents(question, docs, kMaxDocs, kMaxBytes)) {
		out.push_back({"cache:" + docs[i].key, js_slice(js_trim(docs[i].title), 0, 100), docs[i].body, docs[i].url});
	}
	return out;
}

} // namespace concordia::discussion
