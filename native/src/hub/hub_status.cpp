// Domain: service-hub
#include "hub/hub_status.hpp"

#include "shared/iso_time.hpp"

#include <limits>

namespace concordia::hub {

using lapilli::Json;

const char* state_name(ServiceState state) noexcept {
	switch (state) {
	case ServiceState::ok: return "ok";
	case ServiceState::degraded: return "degraded";
	case ServiceState::blocked: return "blocked";
	case ServiceState::unknown: return "unknown";
	}
	return "unknown";
}

const char* attention_kind_name(AttentionKind kind) noexcept {
	switch (kind) {
	case AttentionKind::human_judgment: return "human_judgment";
	case AttentionKind::human_action: return "human_action";
	case AttentionKind::failure: return "failure";
	}
	return "failure";
}

std::optional<std::size_t> utf8_length(std::string_view text) {
	std::size_t count = 0;
	for (std::size_t i = 0; i < text.size();) {
		const auto c = static_cast<unsigned char>(text[i]);
		std::size_t width = 0;
		if (c < 0x80) width = 1;
		else if ((c & 0xE0) == 0xC0) width = 2;
		else if ((c & 0xF0) == 0xE0) width = 3;
		else if ((c & 0xF8) == 0xF0) width = 4;
		else return std::nullopt;
		if (i + width > text.size()) return std::nullopt;
		for (std::size_t k = 1; k < width; ++k) {
			if ((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80) return std::nullopt;
		}
		i += width;
		++count;
	}
	return count;
}

bool is_metric_key(std::string_view key) {
	std::size_t segments = 0;
	std::size_t length = 0;
	for (const char c : key) {
		if (c == '.') {
			if (length == 0) return false;
			++segments;
			length = 0;
			continue;
		}
		const bool allowed = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
		if (!allowed) return false;
		++length;
	}
	if (length == 0) return false;
	return segments + 1 >= 2;
}

bool is_http_url(std::string_view text) {
	std::string_view rest;
	if (text.rfind("https://", 0) == 0) rest = text.substr(8);
	else if (text.rfind("http://", 0) == 0) rest = text.substr(7);
	else return false;
	if (rest.empty() || rest.front() == '/') return false;
	for (const char c : text) {
		if (static_cast<unsigned char>(c) <= 0x20 || c == 0x7F) return false;
	}
	return true;
}

namespace {

struct Fail {
	ValidationError error;
};

[[noreturn]] void fail(std::string path, std::string reason) {
	throw Fail{ValidationError{std::move(path), std::move(reason)}};
}

const Json& require(const Json& object, const char* key, std::string_view path) {
	const auto it = object.find(key);
	if (it == object.end()) fail(std::string(path) + key, "missing");
	return *it;
}

std::string require_string(const Json& object, const char* key, const std::string& path, bool non_empty = true) {
	const Json& value = require(object, key, path);
	if (!value.is_string()) fail(path + key, "not a string");
	auto text = value.get<std::string>();
	if (non_empty && text.empty()) fail(path + key, "empty");
	if (!utf8_length(text)) fail(path + key, "invalid utf-8");
	return text;
}

std::optional<std::string> optional_string(const Json& object, const char* key, const std::string& path) {
	const auto it = object.find(key);
	if (it == object.end() || it->is_null()) return std::nullopt;
	if (!it->is_string()) fail(path + key, "not a string");
	auto text = it->get<std::string>();
	if (!utf8_length(text)) fail(path + key, "invalid utf-8");
	return text;
}

std::int64_t require_time(const Json& object, const char* key, const std::string& path, std::string& raw) {
	raw = require_string(object, key, path);
	const auto ms = shared::parse_iso_ms(raw);
	if (!ms) fail(path + key, "not an ISO 8601 time with offset");
	return *ms;
}

ServiceState parse_state(const std::string& text) {
	if (text == "ok") return ServiceState::ok;
	if (text == "degraded") return ServiceState::degraded;
	if (text == "blocked") return ServiceState::blocked;
	if (text == "unknown") return ServiceState::unknown;
	fail("state", "not one of ok/degraded/blocked/unknown");
}

AttentionKind parse_kind(const std::string& text, const std::string& path) {
	if (text == "human_judgment") return AttentionKind::human_judgment;
	if (text == "human_action") return AttentionKind::human_action;
	if (text == "failure") return AttentionKind::failure;
	fail(path + "kind", "not one of human_judgment/human_action/failure");
}

Metric parse_metric(const Json& value, const std::string& path) {
	if (!value.is_object()) fail(path, "not an object");
	Metric metric;
	metric.key = require_string(value, "key", path + ".");
	if (!is_metric_key(metric.key)) fail(path + ".key", "not a lower-case <target>.<state> key");
	metric.label = require_string(value, "label", path + ".");
	const Json& raw = require(value, "value", path + ".");
	if (raw.is_null()) {
		metric.value = std::nullopt;
	} else if (raw.is_number_unsigned()) {
		const auto v = raw.get<std::uint64_t>();
		if (v > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) fail(path + ".value", "too large");
		metric.value = static_cast<std::int64_t>(v);
	} else if (raw.is_number_integer()) {
		const auto v = raw.get<std::int64_t>();
		if (v < 0) fail(path + ".value", "negative");
		metric.value = v;
	} else if (raw.is_number_float()) {
		//JSON.parse は 12.0 も整数として読むので、小数部が 0 の値は整数として受ける
		const double d = raw.get<double>();
		if (!(d >= 0) || d != static_cast<double>(static_cast<std::int64_t>(d)) || d > 9007199254740991.0) {
			fail(path + ".value", "not a non-negative integer");
		}
		metric.value = static_cast<std::int64_t>(d);
	} else {
		fail(path + ".value", "not a non-negative integer or null");
	}
	metric.unit = optional_string(value, "unit", path + ".");
	return metric;
}

Attention parse_attention(const Json& value, const std::string& path) {
	if (!value.is_object()) fail(path, "not an object");
	Attention item;
	item.id = require_string(value, "id", path + ".");
	item.kind = parse_kind(require_string(value, "kind", path + "."), path + ".");
	item.title = require_string(value, "title", path + ".");
	item.since_ms = require_time(value, "since", path + ".", item.since);
	item.link = optional_string(value, "link", path + ".");
	if (item.link && !is_http_url(*item.link)) fail(path + ".link", "not an http(s) URL");
	const auto owner_it = value.find("owner");
	if (owner_it == value.end()) fail(path + ".owner", "missing");
	if (!owner_it->is_null()) {
		if (!owner_it->is_string() || owner_it->get<std::string>().empty()) fail(path + ".owner", "not a user id or null");
		item.owner = owner_it->get<std::string>();
	}
	return item;
}

HubStatus parse_status(const Json& root) {
	if (!root.is_object()) fail("", "not an object");
	HubStatus status;
	if (require_string(root, "schema", "") != kHubStatusSchemaV1) fail("schema", "not ludiars.hub-status/v1");
	const Json& service = require(root, "service", "");
	if (!service.is_object()) fail("service", "not an object");
	status.service.code = require_string(service, "code", "service.");
	status.service.name = require_string(service, "name", "service.");
	status.service.version = optional_string(service, "version", "service.");
	status.service.revision = optional_string(service, "revision", "service.");
	status.observed_at_ms = require_time(root, "observedAt", "", status.observed_at);
	status.state = parse_state(require_string(root, "state", ""));
	status.summary = require_string(root, "summary", "", false);
	if (*utf8_length(status.summary) > kMaxSummaryChars) fail("summary", "longer than 200 characters");

	const Json& metrics = require(root, "metrics", "");
	if (!metrics.is_array()) fail("metrics", "not an array");
	if (metrics.size() > kMaxMetrics) fail("metrics", "more than 20 items");
	for (std::size_t i = 0; i < metrics.size(); ++i) {
		status.metrics.push_back(parse_metric(metrics[i], "metrics[" + std::to_string(i) + "]"));
	}

	const Json& attention = require(root, "attention", "");
	if (!attention.is_array()) fail("attention", "not an array");
	if (attention.size() > kMaxAttention) fail("attention", "more than 50 items");
	for (std::size_t i = 0; i < attention.size(); ++i) {
		auto item = parse_attention(attention[i], "attention[" + std::to_string(i) + "]");
		for (const auto& seen : status.attention) {
			if (seen.id == item.id) fail("attention[" + std::to_string(i) + "].id", "duplicate id");
		}
		status.attention.push_back(std::move(item));
	}

	if (const auto links = root.find("links"); links != root.end() && !links->is_null()) {
		if (!links->is_object()) fail("links", "not an object");
		status.ui_link = optional_string(*links, "ui", "links.");
		if (status.ui_link && !is_http_url(*status.ui_link)) fail("links.ui", "not an http(s) URL");
	}
	return status;
}

} // namespace

ValidationResult validate_hub_status(const Json& value) {
	try {
		return parse_status(value);
	} catch (const Fail& failure) {
		return failure.error;
	}
}

ValidationResult parse_hub_status(std::string_view body) {
	if (body.size() > kMaxBodyBytes) return ValidationError{"", "body larger than 64 KiB"};
	lapilli::json::JsonLimits limits;
	limits.max_bytes = kMaxBodyBytes;
	limits.max_depth = 16;
	std::string why;
	const auto parsed = lapilli::json::try_parse(body, limits, &why);
	if (!parsed) return ValidationError{"", "not JSON"};
	return validate_hub_status(*parsed);
}

} // namespace concordia::hub
