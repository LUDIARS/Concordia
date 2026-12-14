#include "line_webhook/targets.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <set>

namespace concordia::line_webhook {

using lapilli::Json;

namespace {

constexpr std::size_t kMaxNameLength = 64;
const char* const kKnownKeys[] = {"name", "url", "host", "enabled", "channel", "keywords"};

bool is_lower_name_char(char c) {
	return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
}

//Host ヘッダに入れてよい形 (ホスト名 / IPv4 + 任意のポート)。改行やパスを通さない
bool is_host_value(std::string_view value) {
	const auto colon = value.find(':');
	const std::string_view name = value.substr(0, colon);
	if (name.empty()) return false;
	for (const char c : name) {
		const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-';
		if (!ok) return false;
	}
	if (colon == std::string_view::npos) return true;
	const std::string_view port = value.substr(colon + 1);
	if (port.empty() || port.size() > 5) return false;
	return std::all_of(port.begin(), port.end(), [](char c) { return c >= '0' && c <= '9'; });
}

bool is_http_url(const std::string& raw) {
	const auto url = lapilli::url::parse(raw);
	if (!url) return false;
	return (url->protocol == "http:" || url->protocol == "https:") && url->username.empty() && url->password.empty();
}

std::string name_rule(const char* field) {
	return std::string(field) + " は英小文字・数字・ハイフン (" + std::to_string(kMaxNameLength) + " 文字以内) で書きます";
}

//1 件を読む。壊れていれば理由
std::variant<Target, std::string> parse_entry(const std::string& entry) {
	const auto value = lapilli::json::try_parse(entry);
	if (!value) return std::string("JSON オブジェクトとして読めません");
	if (!value->is_object()) return std::string("JSON オブジェクトではありません");
	for (const auto& [key, _] : value->items()) {
		if (std::find(std::begin(kKnownKeys), std::end(kKnownKeys), key) == std::end(kKnownKeys)) {
			return "未知のキー \"" + key + "\" があります";
		}
	}
	Target target;
	const auto name = value->find("name");
	if (name == value->end() || !name->is_string() || !is_name(name->get<std::string>())) return name_rule("name");
	target.name = name->get<std::string>();
	const auto url = value->find("url");
	if (url == value->end() || !url->is_string() || !is_http_url(url->get<std::string>())) {
		return std::string("url は http:// または https:// の URL で書きます");
	}
	target.url = url->get<std::string>();
	const auto host = value->find("host");
	if (host != value->end() && !host->is_null()) {
		if (!host->is_string() || !is_host_value(host->get<std::string>())) return std::string("host はホスト名 (任意で :ポート) で書きます");
		target.host = host->get<std::string>();
	}
	const auto enabled = value->find("enabled");
	if (enabled == value->end() || !enabled->is_boolean()) return std::string("enabled は true / false で書きます");
	target.enabled = enabled->get<bool>();
	//channel ?? name (null も無いのと同じ)
	const auto channel = value->find("channel");
	if (channel == value->end() || channel->is_null()) {
		target.channel = target.name;
	} else {
		if (!channel->is_string() || !is_name(channel->get<std::string>())) return name_rule("channel");
		target.channel = channel->get<std::string>();
	}
	const auto keywords = value->find("keywords");
	if (keywords != value->end()) {
		auto normalized = normalize_keywords(*keywords);
		if (auto* error = std::get_if<std::string>(&normalized)) return std::move(*error);
		target.keywords = std::move(std::get<std::vector<std::string>>(normalized));
	}
	return target;
}

//設定の生値を 1 行 1 件の文字列にする。空・空白だけは空の一覧、読めなければ nullopt
std::optional<std::vector<std::string>> read_raw_entries(const std::optional<std::string>& raw) {
	if (!raw || lapilli::text::js_trim(*raw).empty()) return std::vector<std::string>{};
	const auto parsed = lapilli::json::try_parse(*raw);
	if (!parsed || !parsed->is_array()) return std::nullopt;
	std::vector<std::string> out;
	for (const auto& item : *parsed) {
		if (item.is_string()) out.push_back(item.get<std::string>());
	}
	return out;
}

} // namespace

bool is_name(std::string_view value) {
	return !value.empty() && value.size() <= kMaxNameLength && std::all_of(value.begin(), value.end(), is_lower_name_char);
}

TargetParse parse_targets(const std::vector<std::string>& entries) {
	TargetParse out;
	std::set<std::string> seen;
	for (std::size_t index = 0; index < entries.size(); ++index) {
		const std::string label = std::to_string(index + 1) + " 件目: ";
		auto parsed = parse_entry(entries[index]);
		if (auto* error = std::get_if<std::string>(&parsed)) {
			out.errors.push_back(label + *error);
			continue;
		}
		auto& target = std::get<Target>(parsed);
		if (!seen.insert(target.name).second) {
			out.errors.push_back(label + "name \"" + target.name + "\" が重複しています");
			continue;
		}
		out.targets.push_back(std::move(target));
	}
	return out;
}

std::vector<Target> channel_services(const std::vector<Target>& targets, std::string_view channel) {
	std::vector<Target> out;
	if (!is_name(channel)) return out;
	for (const auto& target : targets) {
		if (target.channel == channel && target.enabled) out.push_back(target);
	}
	return out;
}

std::vector<std::string> list_channels(const std::vector<Target>& targets) {
	std::vector<std::string> out;
	for (const auto& target : targets) {
		if (std::find(out.begin(), out.end(), target.channel) == out.end()) out.push_back(target.channel);
	}
	return out;
}

std::optional<std::string> validate_entries(const std::vector<std::string>& entries) {
	const auto parsed = parse_targets(entries);
	if (parsed.errors.empty()) return std::nullopt;
	return lapilli::text::js_join(parsed.errors, " / ");
}

std::vector<Target> read_targets(const std::optional<std::string>& raw) {
	const auto entries = read_raw_entries(raw);
	if (!entries) return {};
	return parse_targets(*entries).targets;
}

std::variant<std::vector<std::string>, std::string> normalize_keywords(const Json& value) {
	const std::string not_list = "keywords は文字列の配列で書きます";
	if (!value.is_array()) return not_list;
	if (value.size() > kMaxKeywords) return "keywords は " + std::to_string(kMaxKeywords) + " 個までです";
	std::vector<std::string> keywords;
	for (const auto& item : value) {
		if (!item.is_string()) return not_list;
		auto word = lapilli::text::js_trim(item.get<std::string>());
		if (word.empty() || lapilli::text::js_length(word) > kMaxKeywordLength) {
			return "keywords の各要素は 1〜" + std::to_string(kMaxKeywordLength) + " 文字です";
		}
		if (std::find(keywords.begin(), keywords.end(), word) != keywords.end()) return "keywords に \"" + word + "\" が重複しています";
		keywords.push_back(std::move(word));
	}
	return keywords;
}

std::optional<std::vector<std::string>> replace_target_keywords(const std::optional<std::string>& raw, const std::string& name,
	const std::vector<std::string>& keywords) {
	auto entries = read_raw_entries(raw);
	if (!entries) return std::nullopt;
	bool found = false;
	for (auto& entry : *entries) {
		const auto parsed = parse_entry(entry);
		const auto* target = std::get_if<Target>(&parsed);
		if (!target || target->name != name) continue;
		found = true;
		//{...JSON.parse(entry), keywords}: 既にあるキーは同じ位置のまま差し替え、無ければ後ろに足す
		auto object = lapilli::json::parse(entry);
		object["keywords"] = keywords;
		entry = lapilli::json::stringify(object);
	}
	if (!found) return std::nullopt;
	return entries;
}

} // namespace concordia::line_webhook
