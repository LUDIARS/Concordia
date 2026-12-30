// Domain: team-discussion-conversation
#include "discussion/notion_reads.hpp"

#include <lapilli/url.hpp>

namespace concordia::discussion {

namespace {

const std::string* text_in(const Json& value, const char* key) {
	const auto found = value.find(key);
	return found != value.end() && found->is_string() ? found->get_ptr<const std::string*>() : nullptr;
}

//返事に貼る URL は Notion の物だけ
std::string link_of(const std::string* value, const std::string& id) {
	const auto url = value ? lapilli::url::parse(*value) : std::nullopt;
	if (url && url->protocol == "https:" && url->username.empty() && url->password.empty() && url->port.empty()) {
		const auto host = "." + url->hostname;
		if (host.ends_with(".notion.so") || host.ends_with(".notion.site") || host.ends_with(".notion.com")) return url->href();
	}
	return "https://www.notion.so/" + id;
}

} // namespace

Json material_params(const Sources& sources, const std::string& question) {
	return Json{{"summaryPageId", sources.summary_page_id}, {"rootPageIds", sources.root_page_ids}, {"question", question}};
}

Json page_params(const std::string& page_id) { return Json{{"pageId", page_id}}; }

Json pages_json(const std::vector<Material>& pages) {
	Json out = Json::array();
	for (const auto& page : pages) out.push_back(Json{{"pageId", page.page_id}, {"title", page.title}, {"text", page.text}, {"url", page.url ? Json(*page.url) : Json(nullptr)}});
	return Json{{"pages", std::move(out)}};
}

std::optional<std::vector<Material>> parse_pages(const Json& value) {
	const auto* pages = member(value, "pages");
	if (!pages || !pages->is_array()) return std::nullopt;
	std::vector<Material> out;
	for (const auto& page : *pages) {
		if (!page.is_object()) return std::nullopt;
		const auto id = notion_page_id(text_in(page, "pageId") ? *text_in(page, "pageId") : std::string());
		const auto* title = text_in(page, "title");
		const auto* text = text_in(page, "text");
		if (!id || !title || !text) return std::nullopt;
		out.push_back({*id, *title, *text, link_of(text_in(page, "url"), *id)});
	}
	return out;
}

} // namespace concordia::discussion
