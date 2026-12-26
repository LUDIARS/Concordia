// Domain: knowledge-flow
#include "knowledge/fetch.hpp"

#include <lapilli/text.hpp>

namespace concordia::knowledge {

namespace {

constexpr const char* kNoXKey = "X の投稿は取得できません (X の投稿を読む鍵が無い)";

Fetched unavailable(std::string reason) { return {std::nullopt, std::move(reason), true}; }

Fetched page_of(const std::string& url, const std::string& title, std::string text, const FetchPorts& ports) {
	auto name = lapilli::text::js_trim(title);
	if (name.empty()) name = lapilli::text::split(text, '\n').front();
	return {to_page(url, lapilli::text::js_slice(name, 0, 200), std::move(text), ports.now_iso()), {}, false};
}

Fetched read_notion(const std::string& url, const std::string& page_id, const FetchPorts& ports) {
	if (!ports.notion) return unavailable(std::string("Notion の記事を読めません (") + kNotionTokenEnv + " が無い)");
	try {
		auto material = ports.notion->read_article(page_id);
		if (material.text.empty()) return {std::nullopt, "Notion のページに本文がありません", false};
		return page_of(url, material.title, std::move(material.text), ports);
	} catch (const discussion::NotionError& error) {
		if (error.status == 401) return unavailable("Notion の連携トークンが使えません");
		if (error.status == 400 || error.status == 403 || error.status == 404) return {std::nullopt, "Notion のページを読めません (連携に共有されていないか、URL が違います)", false};
		return {std::nullopt, "Notion のページを読めませんでした", false};
	}
}

} // namespace

void widen_limits(discussion::LinkPorts& link) {
	link.timeout = std::chrono::milliseconds(30'000);
	link.max_bytes = 16u << 20;
	link.max_html = 4u << 20;
	link.max_text = 60'000;
}

Fetched fetch_article(const std::string& url, const FetchPorts& ports) {
	const auto x_post = [&](const std::string& target) { return ports.read_x_post ? ports.read_x_post(target) : unavailable(kNoXKey); };
	if (is_x_url(url)) return x_post(url);
	if (const auto page_id = notion_page_of(url)) return read_notion(url, *page_id, ports);
	auto link = ports.link;
	std::string x_url;	//短い URL から X へ転送された
	link.accept = [&](const lapilli::url::Url& target) {
		if (!is_x_url(target.href())) return;
		x_url = target.href();
		throw discussion::LinkUnavailable(kNoXKey);
	};
	auto found = discussion::read_page(url, link);
	if (!x_url.empty()) return x_post(x_url);
	if (!found.read) return {std::nullopt, found.text, false};
	return page_of(url, found.title, std::move(found.text), ports);
}

} // namespace concordia::knowledge
