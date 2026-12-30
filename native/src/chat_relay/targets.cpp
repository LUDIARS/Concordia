// Domain: discord-chat-relay
#include "chat_relay/targets.hpp"

#include "line_webhook/targets.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <map>
#include <set>
#include <variant>

namespace concordia::chat_relay {

using lapilli::Json;

namespace {

const char* const kKnownKeys[] = {"name", "url", "host", "channelIds", "noticeChannelIds", "enabled"};

//snowflake の文字列の配列なら値を返す (重複は見ない)
std::optional<std::vector<std::string>> channel_list(const Json& value) {
	if (!value.is_array()) return std::nullopt;
	std::vector<std::string> out;
	for (const auto& item : value) {
		if (!item.is_string() || !is_channel_id(item.get<std::string>())) return std::nullopt;
		out.push_back(item.get<std::string>());
	}
	return out;
}

bool has_duplicate(const std::vector<std::string>& ids) {
	return std::set<std::string>(ids.begin(), ids.end()).size() != ids.size();
}

//1 件を読む。壊れていれば理由 (TS 版と同じ順に確かめる)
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
	if (name == value->end() || !name->is_string() || !line_webhook::is_name(name->get<std::string>())) {
		return std::string("name は英小文字・数字・ハイフン (64 文字以内) で書きます");
	}
	target.name = name->get<std::string>();
	const auto url = value->find("url");
	if (url == value->end() || !url->is_string() || !line_webhook::is_http_url(url->get<std::string>())) {
		return std::string("url は http:// または https:// の URL で書きます");
	}
	target.url = url->get<std::string>();
	const auto host = value->find("host");
	if (host != value->end() && !host->is_null()) {
		if (!host->is_string() || !line_webhook::is_host_value(host->get<std::string>())) {
			return std::string("host はホスト名 (任意で :ポート) で書きます");
		}
		target.host = host->get<std::string>();
	}
	const auto channels = value->find("channelIds");
	std::optional<std::vector<std::string>> channel_ids;
	if (channels != value->end()) channel_ids = channel_list(*channels);
	if (!channel_ids || channel_ids->empty()) {
		return std::string("channelIds は Discord のチャンネル ID (数字 17〜20 桁) の配列 (1 件以上) で書きます");
	}
	if (has_duplicate(*channel_ids)) return std::string("channelIds に同じチャンネルが重複しています");
	target.channel_ids = std::move(*channel_ids);
	//省略は空。人の発言のチャンネルと同じ ID は置けない (どちらの扱いか決まらなくなる)
	const auto notices = value->find("noticeChannelIds");
	if (notices != value->end()) {
		auto notice_ids = channel_list(*notices);
		if (!notice_ids) return std::string("noticeChannelIds は Discord のチャンネル ID (数字 17〜20 桁) の配列で書きます");
		if (has_duplicate(*notice_ids)) return std::string("noticeChannelIds に同じチャンネルが重複しています");
		for (const auto& id : *notice_ids) {
			if (std::find(target.channel_ids.begin(), target.channel_ids.end(), id) != target.channel_ids.end()) {
				return "channelId " + id + " が channelIds と noticeChannelIds の両方にあります";
			}
		}
		target.notice_channel_ids = std::move(*notice_ids);
	}
	const auto enabled = value->find("enabled");
	if (enabled == value->end() || !enabled->is_boolean()) return std::string("enabled は true / false で書きます");
	target.enabled = enabled->get<bool>();
	return target;
}

} // namespace

bool is_channel_id(std::string_view value) {
	return value.size() >= 17 && value.size() <= 20 && std::all_of(value.begin(), value.end(), [](char c) { return c >= '0' && c <= '9'; });
}

TargetParse parse_targets(const std::vector<std::string>& entries) {
	TargetParse out;
	std::set<std::string> names;
	std::map<std::string, std::string> owners;
	for (std::size_t index = 0; index < entries.size(); ++index) {
		const std::string label = std::to_string(index + 1) + " 件目: ";
		auto parsed = parse_entry(entries[index]);
		if (auto* error = std::get_if<std::string>(&parsed)) {
			out.errors.push_back(label + *error);
			continue;
		}
		auto& target = std::get<Target>(parsed);
		if (names.count(target.name)) {
			out.errors.push_back(label + "name \"" + target.name + "\" が重複しています");
			continue;
		}
		//同じ発言を 2 か所へ送らない (DCR-INV-01)。お知らせのチャンネルも同じ割り当てに数える (DCR-INV-13)
		std::vector<std::string> owned = target.channel_ids;
		owned.insert(owned.end(), target.notice_channel_ids.begin(), target.notice_channel_ids.end());
		const auto taken = std::find_if(owned.begin(), owned.end(), [&owners](const std::string& id) { return owners.count(id) > 0; });
		if (taken != owned.end()) {
			out.errors.push_back(label + "channelId " + *taken + " は \"" + owners.at(*taken) + "\" に割り当て済みです");
			continue;
		}
		names.insert(target.name);
		for (const auto& id : owned) owners[id] = target.name;
		out.targets.push_back(std::move(target));
	}
	return out;
}

std::optional<std::string> validate_entries(const std::vector<std::string>& entries) {
	const auto parsed = parse_targets(entries);
	if (parsed.errors.empty()) return std::nullopt;
	return lapilli::text::js_join(parsed.errors, " / ");
}

std::vector<Target> read_targets(const std::optional<std::string>& raw) {
	if (!raw || lapilli::text::js_trim(*raw).empty()) return {};
	const auto parsed = lapilli::json::try_parse(*raw);
	if (!parsed || !parsed->is_array()) return {};
	std::vector<std::string> entries;
	for (const auto& item : *parsed) {
		if (item.is_string()) entries.push_back(item.get<std::string>());
	}
	return parse_targets(entries).targets;
}

} // namespace concordia::chat_relay
