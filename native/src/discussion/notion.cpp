// Domain: team-discussion-conversation
#include "discussion/notion.hpp"

#include "knowledge_search/rank.hpp"
#include "shared/unicode.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <cstdlib>
#include <set>

namespace concordia::discussion {

using knowledge_search::rank_documents;
using knowledge_search::SearchDoc;
using lapilli::text::js_slice;
using lapilli::text::js_trim;

namespace {

constexpr const char* kApi = "https://api.notion.com/v1/";
constexpr const char* kVersion = "2025-09-03";
constexpr std::int64_t kGapMs = 334;	//1 秒に 3 回まで
constexpr std::int64_t kStageMs = 45'000;
constexpr std::int64_t kRequestMs = 15'000;
constexpr std::int64_t kMaxRetryAfterMs = 10'000;
constexpr int kMaxRequests = 80;	//まとめ・検索それぞれ
constexpr std::size_t kPageBytes = 64'000;
constexpr std::size_t kMaxChildren = 100;
constexpr int kMaxDepth = 4;	//畳んだ block の深さ
constexpr int kMaxAncestors = 20;
constexpr std::size_t kWords = 3;
constexpr int kHitsPerWord = 10;
constexpr std::size_t kMaxRead = 12;	//本文まで読む候補

//時間か要求の数を使い切った。それまでに読めた分で続ける
struct BudgetSpent {};

std::string text_at(const Json& value, const char* key) {
	const auto* found = member(value, key);
	return found && found->is_string() ? found->get<std::string>() : std::string();
}
bool flag_at(const Json& value, const char* key) {
	const auto* found = member(value, key);
	return found && found->is_boolean() && found->get<bool>();
}

std::string clip_bytes(const std::string& text, std::size_t max) {
	if (text.size() <= max) return text;
	auto end = max;
	while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
	return text.substr(0, end);
}

std::string title_of(const Json& object) {
	std::string title;
	if (const auto* properties = member(object, "properties")) {
		for (const auto& [name, property] : properties->items()) {
			if (text_at(property, "type") == "title") title = plain_text(member(property, "title"));
		}
	} else {
		title = plain_text(member(object, "title"));	//データベース
	}
	title = js_slice(js_trim(title), 0, 200);
	return title.empty() ? "(無題)" : title;
}

std::string url_of(const Json& object, const std::string& id) {
	auto url = text_at(object, "url");
	return url.starts_with("https://") ? url : "https://www.notion.so/" + id;
}

bool in(const std::vector<std::string>& list, const std::string& value) { return std::find(list.begin(), list.end(), value) != list.end(); }

} // namespace

std::string plain_text(const Json* rich_text) {
	std::string out;
	if (!rich_text || !rich_text->is_array()) return out;
	for (const auto& part : *rich_text) {
		const auto* mention = member(part, "mention");
		if (mention && text_at(*mention, "type") == "user") continue;
		out += text_at(part, "plain_text");
	}
	return out;
}

std::string block_markdown(const Json& block) {
	const auto type = text_at(block, "type");
	const auto* value = member(block, type.c_str());
	if (!value || type == "child_page" || type == "child_database") return {};
	if (type == "table_row") {
		std::vector<std::string> cells;
		if (const auto* row = member(*value, "cells"); row && row->is_array()) {
			for (const auto& cell : *row) cells.push_back(plain_text(&cell));
		}
		return lapilli::text::js_join(cells, " | ");
	}
	if (type == "equation") return text_at(*value, "expression");
	const auto text = plain_text(member(*value, "rich_text"));
	if (type.starts_with("heading_") && type.size() == 9) return std::string(static_cast<std::size_t>(std::clamp(type[8] - '0', 1, 6)), '#') + " " + text;
	if (type == "bulleted_list_item" || type == "toggle") return "- " + text;
	if (type == "numbered_list_item") return "1. " + text;
	if (type == "to_do") return (flag_at(*value, "checked") ? "- [x] " : "- [ ] ") + text;
	if (type == "quote") return "> " + text;
	return text;
}

std::vector<std::string> search_words(const std::string& question, std::size_t max) {
	//字の種類が変わる所で切る。ひらがなと記号は区切り
	const auto kind = [](char32_t c) {
		if ((c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z') || (c >= U'0' && c <= U'9')) return 1;
		if ((c >= 0x30A1 && c <= 0x30FA) || c == 0x30FC) return 2;
		if ((c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF) || c == 0x3005) return 3;
		return 0;
	};
	std::vector<std::u32string> words;
	std::u32string word;
	int current = 0;
	const auto flush = [&] {
		if (word.size() >= 2 && std::find(words.begin(), words.end(), word) == words.end()) words.push_back(word);
		word.clear();
	};
	for (const auto c : shared::to_code_points(shared::nfkc(question))) {
		const int next = kind(c);
		if (next != current) flush();
		current = next;
		if (next != 0) word += c;
	}
	flush();
	std::stable_sort(words.begin(), words.end(), [](const auto& a, const auto& b) { return a.size() > b.size(); });
	if (words.size() > max) words.resize(max);
	std::vector<std::string> out;
	for (const auto& w : words) out.push_back(shared::from_code_points(w));
	return out;
}

Json NotionReader::call(Budget& budget, const char* method, const std::string& path, const std::optional<Json>& body) {
	for (int attempt = 0;; ++attempt) {
		if (++budget.requests > kMaxRequests) throw BudgetSpent{};
		std::int64_t wait = 0;
		{
			const std::lock_guard lock(mutex_);
			const auto now = deps_.now_ms();
			const auto slot = std::max(now, last_request_ + kGapMs);
			last_request_ = slot;
			wait = slot - now;
		}
		if (wait > 0) deps_.sleep(std::chrono::milliseconds(wait));
		if (deps_.cancel && *deps_.cancel) throw NotionError("Notion read was cancelled");
		const auto left = budget.deadline - deps_.now_ms();
		if (left <= 0) throw BudgetSpent{};
		lapilli::http::ClientRequest request;
		request.method = method;
		request.url = kApi + path;
		request.headers = {{"authorization", "Bearer " + deps_.token}, {"notion-version", kVersion}, {"content-type", "application/json"}};
		if (body) request.body = lapilli::json::stringify(*body);
		request.redirect = lapilli::http::RedirectMode::error;
		request.timeout = std::chrono::milliseconds(std::min(left, kRequestMs));
		request.max_body = 8u << 20;
		request.cancel = deps_.cancel;
		lapilli::http::ClientResponse response;
		try {
			response = deps_.fetch(request);
		} catch (const std::exception&) {
			throw NotionError("Notion is unreachable");
		}
		if (response.ok()) {
			auto parsed = lapilli::json::try_parse(response.body);
			if (!parsed || !parsed->is_object()) throw NotionError("Notion returned an unexpected response", response.status);
			return std::move(*parsed);
		}
		if (response.status == 429 && attempt == 0) {
			const auto after = static_cast<std::int64_t>(std::strtod(response.header("retry-after").value_or("1").c_str(), nullptr) * 1000);
			if (after >= 0 && after <= kMaxRetryAfterMs) {
				deps_.sleep(std::chrono::milliseconds(after));
				continue;
			}
		}
		throw NotionError("Notion returned HTTP " + std::to_string(response.status), response.status);
	}
}

std::vector<Json> NotionReader::list(Budget& budget, const std::string& path, std::optional<Json> body, std::size_t max) {
	std::vector<Json> out;
	std::string cursor;
	while (true) {
		if (body && !cursor.empty()) (*body)["start_cursor"] = cursor;
		const auto page = body ? call(budget, "POST", path, body)
							   : call(budget, "GET", path + "?page_size=100" + (cursor.empty() ? "" : "&start_cursor=" + lapilli::url::encode_uri_component(cursor)));
		const auto* results = member(page, "results");
		if (!results || !results->is_array()) throw NotionError("Notion returned an unexpected response");
		for (const auto& item : *results) {
			out.push_back(item);
			if (out.size() >= max) return out;
		}
		cursor = text_at(page, "next_cursor");
		if (!flag_at(page, "has_more") || cursor.empty()) return out;
	}
}

std::optional<Json> NotionReader::find(Budget& budget, const char* collection, const std::string& id) {
	try {
		return call(budget, "GET", std::string(collection) + "/" + id);
	} catch (const NotionError& error) {
		//違う種類の ID (400) と、共有されていない・無い (404)。確かめられないので使わない
		if (error.status == 400 || error.status == 403 || error.status == 404) return std::nullopt;
		throw;
	}
}

void NotionReader::read_blocks(Budget& budget, const std::string& block_id, int depth, Page& page) {
	for (const auto& block : list(budget, "blocks/" + block_id + "/children", std::nullopt, 1000)) {
		const auto type = text_at(block, "type");
		const auto id = notion_page_id(text_at(block, "id"));
		if (type == "child_page" && id) {
			if (page.children.size() < kMaxChildren) page.children.push_back({*id, js_trim(text_at(block.at(type), "title"))});
			continue;
		}
		if (type == "child_database" && id) {
			page.databases.push_back(*id);
			continue;
		}
		if (page.text.size() < kPageBytes) {
			if (auto line = block_markdown(block); !js_trim(line).empty()) page.text += line + "\n";
		}
		//別の場所の写しは、指定したページの外の文なので読まない
		const auto* synced = member(block, "synced_block");
		const auto* from = synced ? member(*synced, "synced_from") : nullptr;
		if (flag_at(block, "has_children") && id && depth < kMaxDepth && page.text.size() < kPageBytes && (!from || from->is_null())) read_blocks(budget, *id, depth + 1, page);
	}
}

NotionReader::Page NotionReader::read_page(Budget& budget, const std::string& id) {
	const auto object = call(budget, "GET", "pages/" + id);
	if (flag_at(object, "in_trash") || flag_at(object, "archived")) throw NotionError("the Notion page is in the trash");
	Page page{id, title_of(object), url_of(object, id), {}, {}, {}};
	read_blocks(budget, id, 0, page);
	page.text = js_trim(clip_bytes(page.text, kPageBytes));
	return page;
}

void NotionReader::add_rows(Budget& budget, const std::string& database_id, std::vector<Child>& out) {
	const auto database = find(budget, "databases", database_id);
	const auto* sources = database ? member(*database, "data_sources") : nullptr;
	if (!sources || !sources->is_array()) return;
	for (const auto& source : *sources) {
		const auto id = notion_page_id(text_at(source, "id"));
		if (!id || out.size() >= kMaxChildren) continue;
		for (const auto& row : list(budget, "data_sources/" + *id + "/query", Json{{"page_size", 100}}, kMaxChildren - out.size())) {
			const auto page = notion_page_id(text_at(row, "id"));
			if (page && !flag_at(row, "in_trash")) out.push_back({*page, title_of(row)});
		}
	}
}

void NotionReader::add_children(Budget& budget, const std::string& root_id, std::vector<Child>& out) {
	if (!find(budget, "pages", root_id)) {
		add_rows(budget, root_id, out);	//ルートがデータベース
		return;
	}
	Page page;
	read_blocks(budget, root_id, 0, page);
	for (auto& child : page.children) out.push_back(std::move(child));
	for (const auto& database : page.databases) add_rows(budget, database, out);
}

Material NotionReader::read_summary(const std::string& id) {
	Budget budget{deps_.now_ms() + kStageMs, 0};
	const auto page = read_page(budget, id);
	if (is_summary_title(page.title)) return {page.id, page.title, page.text, page.url};
	if (auto section = summary_section(page.text); section && !section->empty()) return {page.id, js_slice(page.title, 0, 100), *section, page.url};
	auto children = page.children;
	for (const auto& database : page.databases) add_rows(budget, database, children);
	std::erase_if(children, [](const Child& child) { return !is_summary_title(child.title); });
	if (children.size() != 1) throw NotionError("the Notion summary is unavailable or ambiguous");
	const auto child = read_page(budget, children[0].id);
	if (!is_summary_title(child.title)) throw NotionError("the Notion summary is unavailable");
	return {child.id, child.title, child.text, child.url};
}

std::optional<std::vector<std::string>> NotionReader::ancestors(Budget& budget, const Json& object, const std::vector<std::string>& roots,
	std::map<std::string, std::optional<Json>>& known) {
	std::vector<std::string> path;
	auto current = object;
	for (int depth = 0; depth < kMaxAncestors; ++depth) {
		const auto* parent = member(current, "parent");
		if (!parent) return std::nullopt;
		std::optional<std::string> next;
		const char* collection = nullptr;
		//data source の親は、一緒に書いてあるデータベースへ直に進む
		for (const auto& [key, name] : {std::pair{"data_source_id", "data_sources"}, std::pair{"database_id", "databases"}, std::pair{"page_id", "pages"}, std::pair{"block_id", "blocks"}}) {
			const auto id = notion_page_id(text_at(*parent, key));
			if (!id) continue;
			path.push_back(*id);
			if (in(roots, *id)) return path;
			next = id;
			collection = name;
		}
		if (!next) return std::nullopt;	//ワークスペースの直下
		const auto cached = known.find(*next);
		const auto found = cached != known.end() ? cached->second : known.emplace(*next, find(budget, collection, *next)).first->second;
		if (!found) return std::nullopt;
		current = *found;
	}
	return std::nullopt;
}

std::vector<Material> NotionReader::search(const std::string& question, const std::vector<std::string>& roots) {
	struct Found {
		FoundArticle article;
		bool hit = false;	//検索で見つかった
	};
	Budget budget{deps_.now_ms() + kStageMs, 0};
	std::vector<Found> found;
	const auto add = [&](const std::string& id, const std::string& title, std::vector<std::string> path, bool hit) {
		if (in(roots, id) || std::any_of(found.begin(), found.end(), [&](const Found& f) { return f.article.id == id; })) return;
		found.push_back({{id, title, {}, std::move(path)}, hit});
	};
	std::vector<SearchDoc> docs;
	std::vector<const Found*> read;
	bool spent = false;
	try {
		std::map<std::string, std::optional<Json>> known;
		for (const auto& word : search_words(question, kWords)) {
			for (const auto& page : list(budget, "search", Json{{"query", word}, {"filter", Json{{"property", "object"}, {"value", "page"}}}, {"page_size", kHitsPerWord}}, kHitsPerWord)) {
				const auto id = notion_page_id(text_at(page, "id"));
				if (!id || flag_at(page, "in_trash")) continue;
				//親をたどってルートに着かない物は、題も本文も使わない
				if (auto path = ancestors(budget, page, roots, known)) add(*id, title_of(page), std::move(*path), true);
			}
		}
		for (const auto& root : roots) {
			std::vector<Child> children;
			add_children(budget, root, children);
			for (const auto& child : children) add(child.id, child.title, {root}, false);
		}
	} catch (const BudgetSpent&) {
		spent = true;
	}

	//題の合う物、検索で見つかった物、ルートの直下の順に本文を読む
	std::vector<SearchDoc> titles;
	for (const auto& f : found) titles.push_back({f.article.id, f.article.title, std::nullopt, {}, {}});
	auto order = rank_documents(question, titles, kMaxRead, static_cast<std::size_t>(-1));
	for (const bool hit : {true, false}) {
		for (std::size_t i = 0; i < found.size() && order.size() < kMaxRead; ++i) {
			if (found[i].hit == hit && std::find(order.begin(), order.end(), i) == order.end()) order.push_back(i);
		}
	}
	try {
		for (const auto i : order) {
			auto& article = found[i].article;
			try {
				article.text = read_page(budget, article.id).text;
			} catch (const NotionError& error) {
				if (error.status != 400 && error.status != 403 && error.status != 404) throw;
				continue;
			}
			docs.push_back({article.id, article.title, std::nullopt, article.text, {}});
			read.push_back(&found[i]);
		}
	} catch (const BudgetSpent&) {
		spent = true;
	}
	if (spent && docs.empty()) throw NotionError("the Notion search did not finish in time");
	std::vector<FoundArticle> ranked;
	for (const auto i : rank_documents(question, docs, docs.size(), static_cast<std::size_t>(-1))) ranked.push_back(read[i]->article);
	return accept_articles(ranked, roots);
}

Material NotionReader::read_article(const std::string& page_id) {
	Budget budget{deps_.now_ms() + kStageMs, 0};
	try {
		auto page = read_page(budget, page_id);
		return {std::move(page.id), std::move(page.title), std::move(page.text), std::move(page.url)};
	} catch (const BudgetSpent&) {
		throw NotionError("the Notion page was not read in time");
	}
}

std::vector<Material> NotionReader::read(const Sources& sources, const std::string& question, const std::function<bool()>& still_eligible) {
	std::vector<Material> out;
	try {
		out.push_back(read_summary(sources.summary_page_id));
	} catch (const BudgetSpent&) {
		throw NotionError("the Notion summary was not read in time");
	}
	if (sources.root_page_ids.empty()) return out;
	if (!still_eligible()) throw NotionError("the Notion sources changed");
	for (auto& article : search(question, sources.root_page_ids)) {
		if (article.page_id != out.front().page_id) out.push_back(std::move(article));
	}
	return out;
}

} // namespace concordia::discussion
