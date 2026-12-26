// Domain: line-webhook-relay
#include "line_webhook/routing.hpp"

#include "line_webhook/replies.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <cmath>
#include <map>

namespace concordia::line_webhook {

using lapilli::Json;

namespace {

//Number.isInteger の値。そうでなければ nullopt
std::optional<double> integer_value(const Json& value) {
	if (!value.is_number()) return std::nullopt;
	const double number = lapilli::json::js_number_value(value);
	if (!std::isfinite(number) || std::trunc(number) != number) return std::nullopt;
	return number;
}

bool is_js_digit(char16_t c) {
	return (c >= u'0' && c <= u'9') || (c >= u'０' && c <= u'９');
}

//String(event.type)。文字列でなければ、どの種類とも一致しない値
std::string event_type(const Json& event) {
	const auto it = event.find("type");
	return it != event.end() && it->is_string() ? it->get<std::string>() : std::string();
}

bool is_text_message(const Json& event) {
	const auto it = event.find("message");
	if (it == event.end() || !it->is_object()) return false;
	const auto type = it->find("type");
	return type != it->end() && type->is_string() && type->get_ref<const std::string&>() == "text";
}

std::optional<std::string> non_empty_string(const Json& object, const char* key) {
	const auto it = object.find(key);
	if (it == object.end() || !it->is_string() || it->get_ref<const std::string&>().empty()) return std::nullopt;
	return it->get<std::string>();
}

} // namespace

bool is_js_space(char16_t c) noexcept {
	switch (c) {
	case u'\t': case u'\n': case u'\v': case u'\f': case u'\r': case u' ':
	case u' ': case u' ': case u' ': case u' ': case u' ': case u' ': case u'　': case u'﻿':
		return true;
	default:
		return c >= u' ' && c <= u' ';
	}
}

std::string routing_text(const Json& message) {
	const auto text_it = message.find("text");
	const std::string text = text_it != message.end() && text_it->is_string() ? text_it->get<std::string>() : std::string();
	std::u16string units = lapilli::text::to_utf16(text);
	struct Range {
		double start;
		double end;
	};
	std::vector<Range> ranges;
	const auto mention = message.find("mention");
	if (mention != message.end() && mention->is_object()) {
		const auto mentionees = mention->find("mentionees");
		if (mentionees != mention->end() && mentionees->is_array()) {
			for (const auto& item : *mentionees) {
				if (!item.is_object()) continue;
				const auto self = item.find("isSelf");
				if (self == item.end() || !self->is_boolean() || !self->get<bool>()) continue;
				const auto index = item.find("index");
				const auto length = item.find("length");
				if (index == item.end() || length == item.end()) continue;
				const auto start = integer_value(*index);
				const auto size = integer_value(*length);
				if (!start || !size) continue;
				const Range range{*start, *start + *size};
				//index / length は UTF-16 の位置
				if (range.start >= 0 && range.end <= static_cast<double>(units.size()) && range.start < range.end) ranges.push_back(range);
			}
		}
	}
	//後ろから削ると前の位置がずれない (並べ替えは安定)
	std::stable_sort(ranges.begin(), ranges.end(), [](const Range& a, const Range& b) { return a.start > b.start; });
	for (const auto& range : ranges) {
		//String#slice と同じく、短くなった後の範囲外は端に丸める
		const auto clamp = [&units](double value) { return std::min(static_cast<std::size_t>(value), units.size()); };
		const std::size_t start = clamp(range.start);
		const std::size_t end = std::max(start, clamp(range.end));
		units = units.substr(0, start) + units.substr(end);
	}
	return lapilli::text::js_trim_start(lapilli::text::to_utf8(units));
}

std::optional<std::size_t> match_service_keyword(std::string_view text, const std::vector<Target>& services) {
	std::optional<std::size_t> best;
	std::size_t best_length = 0;
	for (std::size_t index = 0; index < services.size(); ++index) {
		for (const auto& word : services[index].keywords) {
			if (word.empty() || !lapilli::text::starts_with(text, word)) continue;
			const auto length = lapilli::text::js_length(word);
			if (!best || length > best_length) {
				best = index;
				best_length = length;
			}
		}
	}
	return best;
}

bool is_link_command(std::string_view text) {
	//末尾の空白を落としてから /^つなぐ[\s　]*[0-9０-９][0-9０-９\s　]*$/
	const std::u16string units = lapilli::text::to_utf16(lapilli::text::js_trim_end(text));
	const std::u16string head = u"つなぐ";
	if (units.compare(0, head.size(), head) != 0) return false;
	std::size_t at = head.size();
	while (at < units.size() && is_js_space(units[at])) ++at;
	if (at >= units.size() || !is_js_digit(units[at])) return false;
	for (++at; at < units.size(); ++at) {
		if (!is_js_digit(units[at]) && !is_js_space(units[at])) return false;
	}
	return true;
}

std::optional<Talk> talk_of(const Json& event) {
	const auto source = event.find("source");
	if (source == event.end() || !source->is_object()) return std::nullopt;
	if (auto id = non_empty_string(*source, "groupId")) return Talk{std::move(*id), "group"};
	if (auto id = non_empty_string(*source, "roomId")) return Talk{std::move(*id), "room"};
	if (auto id = non_empty_string(*source, "userId")) return Talk{std::move(*id), "user"};
	return std::nullopt;
}

std::vector<Delivery> route_events(const std::vector<Json>& events, const std::vector<Target>& services, const TalkLinksOf& links) {
	std::vector<Delivery> deliveries;
	std::vector<std::size_t> service_of;
	std::map<std::pair<std::string, std::string>, std::size_t> slot;
	const auto add = [&](std::size_t service, const Talk& talk, Json event, bool link_requested) {
		const auto key = std::make_pair(services[service].name, talk.id);
		auto it = slot.find(key);
		if (it == slot.end()) {
			it = slot.emplace(key, deliveries.size()).first;
			deliveries.push_back(Delivery{services[service], talk, {}, false});
			service_of.push_back(service);
		}
		auto& delivery = deliveries[it->second];
		delivery.events.push_back(std::move(event));
		delivery.link_requested = delivery.link_requested || link_requested;
	};

	for (const auto& event : events) {
		const auto talk = talk_of(event);
		if (!talk) continue;
		const auto talk_links = links(talk->id);
		const auto has_link = [&talk_links](const std::string& name, bool default_only) {
			return std::any_of(talk_links.begin(), talk_links.end(),
				[&](const TalkLink& link) { return link.service == name && (!default_only || link.is_default); });
		};
		std::optional<std::size_t> usual;
		for (std::size_t i = 0; i < services.size(); ++i) {
			if (has_link(services[i].name, true)) {
				usual = i;
				break;
			}
		}
		const std::string type = event_type(event);

		if (type == "follow" || type == "join") {
			//全サービスへ回すイベント (挨拶)
			for (std::size_t i = 0; i < services.size(); ++i) add(i, *talk, event, false);
		} else if (type == "leave" || type == "memberLeft" || type == "memberJoined") {
			//つながっている全サービスへ回すイベント
			for (std::size_t i = 0; i < services.size(); ++i) {
				if (has_link(services[i].name, false)) add(i, *talk, event, false);
			}
		} else if (type == "postback") {
			const auto postback = event.find("postback");
			const Json data = postback != event.end() && postback->is_object() && postback->contains("data") ? (*postback)["data"] : Json();
			const auto unwrapped = unwrap_postback_data(data);
			if (!unwrapped) continue;
			const auto found = std::find_if(services.begin(), services.end(), [&](const Target& t) { return t.name == unwrapped->service; });
			if (found == services.end()) continue;
			//{...event, postback: {...postback, data: 外した data}} (キーの位置はそのまま)
			Json rewritten = event;
			rewritten["postback"]["data"] = unwrapped->data;
			add(static_cast<std::size_t>(found - services.begin()), *talk, std::move(rewritten), false);
		} else if (type == "message" && is_text_message(event)) {
			const auto text = routing_text(event["message"]);
			if (is_link_command(text)) {
				for (std::size_t i = 0; i < services.size(); ++i) add(i, *talk, event, true);
				continue;
			}
			const auto called = match_service_keyword(text, services);
			if (called) add(*called, *talk, event, false);
			else if (usual) add(*usual, *talk, event, false);
		} else if (usual) {
			//言葉の無いその他のイベント (画像・スタンプ等) は、そのトークのふだんの相手へ
			add(*usual, *talk, event, false);
		}
	}

	std::vector<std::size_t> order(deliveries.size());
	for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
	std::stable_sort(order.begin(), order.end(), [&service_of](std::size_t a, std::size_t b) { return service_of[a] < service_of[b]; });
	std::vector<Delivery> sorted;
	sorted.reserve(order.size());
	for (const auto index : order) sorted.push_back(std::move(deliveries[index]));
	return sorted;
}

std::vector<Talk> left_talks(const std::vector<Json>& events) {
	std::vector<Talk> talks;
	for (const auto& event : events) {
		if (event_type(event) != "leave") continue;
		auto talk = talk_of(event);
		if (!talk) continue;
		//Map#set: 同じトークは最初の位置のまま値だけ置き換わる
		auto it = std::find_if(talks.begin(), talks.end(), [&](const Talk& t) { return t.id == talk->id; });
		if (it == talks.end()) talks.push_back(std::move(*talk));
		else *it = std::move(*talk);
	}
	return talks;
}

} // namespace concordia::line_webhook
