// Domain: service-status
#include "service_status/selection.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::service_status {

using lapilli::json::Json;

namespace {

constexpr const char* kSelectionKey = "service_status_selection";
constexpr std::size_t kMaxSites = 200;
constexpr std::size_t kMaxSiteLength = 120;
constexpr std::size_t kMaxServices = 1000;
constexpr std::size_t kMaxServiceLength = 1500;

bool is_list(const std::vector<std::string>& items, std::size_t max_items, std::size_t max_length) {
	return items.size() <= max_items && std::all_of(items.begin(), items.end(), [&](const std::string& item) {
		return !item.empty() && lapilli::text::js_length(item) <= max_length;
	});
}

std::optional<std::vector<std::string>> strings(const Json& object, const char* key) {
	const auto it = object.find(key);
	if (it == object.end() || !it->is_array()) return std::nullopt;
	if (!std::all_of(it->begin(), it->end(), [](const Json& item) { return item.is_string(); })) return std::nullopt;
	return it->get<std::vector<std::string>>();
}

std::vector<std::string> sorted_unique(std::vector<std::string> items) {
	std::sort(items.begin(), items.end(), [](const std::string& a, const std::string& b) { return lapilli::text::js_compare(a, b) < 0; });
	items.erase(std::unique(items.begin(), items.end()), items.end());
	return items;
}

} // namespace

bool is_site_list(const std::vector<std::string>& sites) { return is_list(sites, kMaxSites, kMaxSiteLength); }

std::optional<StatusSelection> parse_selection(const Json& value) {
	if (!value.is_object() || value.size() != 2) return std::nullopt;
	auto sites = strings(value, "sites");
	auto services = strings(value, "services");
	if (!sites || !services || !is_site_list(*sites) || !is_list(*services, kMaxServices, kMaxServiceLength)) return std::nullopt;
	return StatusSelection{std::move(*sites), std::move(*services)};
}

Json selection_json(const StatusSelection& selection) { return Json{{"sites", selection.sites}, {"services", selection.services}}; }

StatusStore subsidiary_store(StatusStore headquarters, const std::string& subsidiary_id) {
	const auto prefix = "sub:" + subsidiary_id + "::";
	return StatusStore{
		[get = headquarters.get, prefix](const std::string& key) { return get(prefix + key); },
		[set = headquarters.set, prefix](const std::string& key, const std::string& value) { set(prefix + key, value); },
	};
}

StatusSelection read_selection(const StatusStore& subsidiary) {
	const auto raw = subsidiary.get(kSelectionKey);
	const auto parsed = raw ? lapilli::json::try_parse(*raw) : std::nullopt;
	return parsed ? parse_selection(*parsed).value_or(StatusSelection{}) : StatusSelection{};
}

void write_selection(const StatusStore& subsidiary, const StatusSelection& selection) {
	const StatusSelection saved{sorted_unique(selection.sites), sorted_unique(selection.services)};
	subsidiary.set(kSelectionKey, lapilli::json::stringify(selection_json(saved)));
}

} // namespace concordia::service_status
