// Domain: http-interface
#include "http/zod_schema.hpp"

#include "http/zod_check.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::http::zod {

using detail::Context;
using detail::Parsed;
using detail::Status;

namespace {

std::string received_type(const Json* data) { return data ? zod_type(*data) : "undefined"; }

Json path_with(const Json& path, Json key) {
	Json out = path;
	out.push_back(std::move(key));
	return out;
}

//issue の data に path (と、まだ無ければ message) を足して記録する。message の位置は data に入っていればそのまま (zod と同じ鍵の順)
void add_issue(Context& ctx, Json issue, const Json& path, const std::string& message = {}) {
	Json full = path;
	if (const auto it = issue.find("path"); it != issue.end()) {
		for (const auto& key : *it) full.push_back(key);
	}
	issue["path"] = std::move(full);
	if (!issue.contains("message")) issue["message"] = message;
	ctx.issues.push_back(std::move(issue));
}

Parsed invalid_type(Context& ctx, const Json& path, const std::string& expected, const Json* data) {
	const auto received = received_type(data);
	add_issue(ctx, Json{{"code", "invalid_type"}, {"expected", expected}, {"received", received}}, path,
		received == "undefined" ? "Required" : "Expected " + expected + ", received " + received);
	return {Status::Aborted, std::nullopt};
}

std::string quoted_list(const std::vector<std::string>& values, std::string_view separator) {
	std::string out;
	for (const auto& value : values) {
		if (!out.empty()) out += separator;
		out += "'" + value + "'";
	}
	return out;
}

Json size_issue(bool too_small, std::size_t limit, const char* type, bool exact, const std::optional<std::string>& message) {
	const std::string noun = std::string(type) == "string" ? "String must contain " : "Array must contain ";
	const std::string unit = std::string(type) == "string" ? " character(s)" : " element(s)";
	return Json{{"code", too_small ? "too_small" : "too_big"}, {too_small ? "minimum" : "maximum", limit}, {"type", type}, {"inclusive", true},
		{"exact", exact}, {"message", message.value_or(noun + (exact ? "exactly " : too_small ? "at least " : "at most ") + std::to_string(limit) + unit)}};
}

//zod v3 の datetimeRegex({ offset: true }): YYYY-MM-DDTHH:MM[:SS[.sss…]](Z|±HH[:]MM)。日付は月の日数と閏年まで見る
bool is_offset_datetime(std::string_view text) {
	std::size_t at = 0;
	const auto digits = [&](std::size_t count) {
		int value = 0;
		for (std::size_t i = 0; i < count; ++i, ++at) {
			if (at >= text.size() || text[at] < '0' || text[at] > '9') return -1;
			value = value * 10 + (text[at] - '0');
		}
		return value;
	};
	const auto take = [&](char c) { return at < text.size() && text[at] == c && (++at, true); };
	const int year = digits(4);
	if (year < 0 || !take('-')) return false;
	const int month = digits(2);
	if (month < 1 || month > 12 || !take('-')) return false;
	const int day = digits(2);
	static constexpr int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
	if (day < 1 || day > kDays[month - 1] + (month == 2 && leap ? 1 : 0) || !take('T')) return false;
	const int hour = digits(2);
	if (hour < 0 || hour > 23 || !take(':')) return false;
	const int minute = digits(2);
	if (minute < 0 || minute > 59) return false;
	if (take(':')) {
		const int second = digits(2);
		if (second < 0 || second > 59) return false;
		if (take('.')) {
			if (digits(1) < 0) return false;
			while (at < text.size() && text[at] >= '0' && text[at] <= '9') ++at;
		}
	}
	if (take('Z')) return at == text.size();
	if (!take('+') && !take('-')) return false;
	if (digits(2) < 0) return false;
	(void)take(':');
	return digits(2) >= 0 && at == text.size();
}

std::string number_text(double value) { return lapilli::json::number_to_js_string(value); }

Json number_value(double value) {
	if (std::trunc(value) == value && std::abs(value) < 9007199254740992.0) return static_cast<std::int64_t>(value);
	return value;
}

} // namespace

std::string Outcome::message() const { return lapilli::json::stringify(Json(issues), 2); }

Json Outcome::flatten() const {
	Json form = Json::array();
	Json fields = Json::object();
	for (const auto& issue : issues) {
		const auto& path = issue.at("path");
		if (path.empty()) {
			form.push_back(issue.at("message"));
			continue;
		}
		const auto& head = path.front();
		const auto key = head.is_string() ? head.get<std::string>() : lapilli::json::stringify(head);
		if (!fields.contains(key)) fields[key] = Json::array();
		fields[key].push_back(issue.at("message"));
	}
	return Json{{"formErrors", std::move(form)}, {"fieldErrors", std::move(fields)}};
}

lapilli::http::ServerResponse Outcome::message_response() const {
	return lapilli::http::ServerResponse::json(400, lapilli::json::stringify(Json{{"error", message()}}));
}

lapilli::http::ServerResponse Outcome::invalid_body_response() const {
	return lapilli::http::ServerResponse::json(400, lapilli::json::stringify(Json{{"error", "invalid_body"}, {"detail", flatten()}}));
}

Outcome Type::parse(const Json* data) const {
	Context ctx;
	auto parsed = run(data, Json::array(), ctx);
	Outcome out;
	out.issues = std::move(ctx.issues);
	if (parsed.status == Status::Valid) out.value = parsed.value ? std::move(*parsed.value) : Json(nullptr);
	return out;
}

Type Type::optional() const {
	return Type([inner = *this](const Json* data, const Json& path, Context& ctx) -> Parsed {
		if (!data) return {};
		return inner.run(data, path, ctx);
	});
}

Type Type::nullable() const {
	return Type([inner = *this](const Json* data, const Json& path, Context& ctx) -> Parsed {
		if (data && data->is_null()) return {Status::Valid, Json(nullptr)};
		return inner.run(data, path, ctx);
	});
}

Type Type::default_value(Json value) const {
	return Type([inner = *this, value = std::move(value)](const Json* data, const Json& path, Context& ctx) -> Parsed {
		return inner.run(data ? data : &value, path, ctx);
	});
}

Type Type::refine(std::function<bool(const Json&)> check, std::string message, std::vector<std::string> issue_path) const {
	return Type([inner = *this, check = std::move(check), message = std::move(message), issue_path = std::move(issue_path)](
					const Json* data, const Json& path, Context& ctx) -> Parsed {
		auto parsed = inner.run(data, path, ctx);
		if (parsed.status == Status::Aborted) return parsed;
		if (check(parsed.value ? *parsed.value : Json(nullptr))) return parsed;
		Json issue{{"code", "custom"}, {"message", message}};
		if (!issue_path.empty()) issue["path"] = issue_path;
		add_issue(ctx, std::move(issue), path);
		parsed.status = Status::Dirty;
		return parsed;
	});
}

Type Type::transform(std::function<Json(const Json&)> map) const {
	return Type([inner = *this, map = std::move(map)](const Json* data, const Json& path, Context& ctx) -> Parsed {
		auto parsed = inner.run(data, path, ctx);
		if (parsed.status != Status::Valid) return {Status::Aborted, std::nullopt};
		parsed.value = map(parsed.value ? *parsed.value : Json(nullptr));
		return parsed;
	});
}

StringType::StringType(std::vector<Check> checks)
	: Type([checks](const Json* data, const Json& path, Context& ctx) -> Parsed {
		  if (!data || !data->is_string()) return invalid_type(ctx, path, "string", data);
		  auto value = data->get<std::string>();
		  Status status = Status::Valid;
		  for (const auto& check : checks) {
			  if (auto issue = check(value)) {
				  add_issue(ctx, std::move(*issue), path);
				  status = Status::Dirty;
			  }
		  }
		  return {status, Json(std::move(value))};
	  }),
	  checks_(std::move(checks)) {}

StringType StringType::with(Check check) const {
	auto checks = checks_;
	checks.push_back(std::move(check));
	return StringType(std::move(checks));
}

StringType StringType::trim() const {
	return with([](std::string& value) -> std::optional<Json> {
		value = lapilli::text::js_trim(value);
		return std::nullopt;
	});
}

StringType StringType::min(std::size_t length, std::optional<std::string> message) const {
	return with([length, message = std::move(message)](std::string& value) -> std::optional<Json> {
		if (lapilli::text::js_length(value) >= length) return std::nullopt;
		return size_issue(true, length, "string", false, message);
	});
}

StringType StringType::max(std::size_t length, std::optional<std::string> message) const {
	return with([length, message = std::move(message)](std::string& value) -> std::optional<Json> {
		if (lapilli::text::js_length(value) <= length) return std::nullopt;
		return size_issue(false, length, "string", false, message);
	});
}

StringType StringType::length(std::size_t length) const {
	return with([length](std::string& value) -> std::optional<Json> {
		const auto actual = lapilli::text::js_length(value);
		if (actual == length) return std::nullopt;
		return size_issue(actual < length, length, "string", true, std::nullopt);
	});
}

StringType StringType::regex(std::function<bool(std::string_view)> matches, std::string message) const {
	return with([matches = std::move(matches), message = std::move(message)](std::string& value) -> std::optional<Json> {
		if (matches(value)) return std::nullopt;
		return Json{{"validation", "regex"}, {"code", "invalid_string"}, {"message", message}};
	});
}

StringType StringType::url(std::string message) const {
	return with([message = std::move(message)](std::string& value) -> std::optional<Json> {
		if (lapilli::url::parse(value)) return std::nullopt;
		return Json{{"validation", "url"}, {"code", "invalid_string"}, {"message", message}};
	});
}

StringType StringType::uuid() const {
	return with([](std::string& value) -> std::optional<Json> {
		bool ok = value.size() == 36;
		for (std::size_t i = 0; ok && i < value.size(); ++i) ok = i == 8 || i == 13 || i == 18 || i == 23 ? value[i] == '-' : std::isxdigit(static_cast<unsigned char>(value[i])) != 0;
		if (ok) return std::nullopt;
		return Json{{"validation", "uuid"}, {"code", "invalid_string"}, {"message", "Invalid uuid"}};
	});
}

StringType StringType::datetime_offset() const {
	return with([](std::string& value) -> std::optional<Json> {
		if (is_offset_datetime(value)) return std::nullopt;
		return Json{{"code", "invalid_string"}, {"validation", "datetime"}, {"message", "Invalid datetime"}};
	});
}

NumberType::NumberType(std::vector<Check> checks)
	: Type([checks](const Json* data, const Json& path, Context& ctx) -> Parsed {
		  if (!data || !data->is_number()) return invalid_type(ctx, path, "number", data);
		  const double value = lapilli::json::js_number_value(*data);
		  Status status = Status::Valid;
		  for (const auto& check : checks) {
			  if (auto issue = check(value)) {
				  add_issue(ctx, std::move(*issue), path);
				  status = Status::Dirty;
			  }
		  }
		  return {status, *data};
	  }),
	  checks_(std::move(checks)) {}

NumberType NumberType::with(Check check) const {
	auto checks = checks_;
	checks.push_back(std::move(check));
	return NumberType(std::move(checks));
}

NumberType NumberType::integer() const {
	return with([](double value) -> std::optional<Json> {
		if (std::trunc(value) == value) return std::nullopt;
		return Json{{"code", "invalid_type"}, {"expected", "integer"}, {"received", "float"}, {"message", "Expected integer, received float"}};
	});
}

NumberType NumberType::bound(double limit, bool inclusive, bool lower) const {
	return with([limit, inclusive, lower](double value) -> std::optional<Json> {
		const bool bad = lower ? (inclusive ? value < limit : value <= limit) : (inclusive ? value > limit : value >= limit);
		if (!bad) return std::nullopt;
		const std::string message = std::string("Number must be ") + (lower ? "greater" : "less") + " than " + (inclusive ? "or equal to " : "") + number_text(limit);
		return Json{{"code", lower ? "too_small" : "too_big"}, {lower ? "minimum" : "maximum", number_value(limit)}, {"type", "number"},
			{"inclusive", inclusive}, {"exact", false}, {"message", message}};
	});
}

ObjectType::ObjectType(Shape shape, Unknown unknown)
	: Type([shape, unknown](const Json* data, const Json& path, Context& ctx) -> Parsed {
		  if (!data || !data->is_object()) return invalid_type(ctx, path, "object", data);
		  Status status = Status::Valid;
		  Json out = Json::object();
		  for (const auto& [name, type] : shape) {
			  const auto it = data->find(name);
			  auto parsed = type.run(it == data->end() ? nullptr : &*it, path_with(path, name), ctx);
			  if (parsed.status == Status::Aborted) status = Status::Aborted;
			  else if (parsed.status == Status::Dirty && status == Status::Valid) status = Status::Dirty;
			  if (parsed.value) out[name] = std::move(*parsed.value);
		  }
		  if (unknown != Unknown::Strip) {
			  std::vector<std::string> extra;
			  for (const auto& [name, value] : data->items()) {
				  const bool known = std::any_of(shape.begin(), shape.end(), [&name](const auto& entry) { return entry.first == name; });
				  if (known) continue;
				  extra.push_back(name);
				  if (unknown == Unknown::Passthrough) out[name] = value;
			  }
			  if (unknown == Unknown::Strict && !extra.empty()) {
				  add_issue(ctx, Json{{"code", "unrecognized_keys"}, {"keys", extra}}, path, "Unrecognized key(s) in object: " + quoted_list(extra, ", "));
				  if (status == Status::Valid) status = Status::Dirty;
			  }
		  }
		  if (status == Status::Aborted) return {status, std::nullopt};
		  return {status, std::move(out)};
	  }),
	  shape_(std::move(shape)),
	  unknown_(unknown) {}

ObjectType ObjectType::extend(const Shape& more) const {
	auto shape = shape_;
	for (const auto& entry : more) {
		const auto it = std::find_if(shape.begin(), shape.end(), [&entry](const auto& known) { return known.first == entry.first; });
		if (it == shape.end()) shape.push_back(entry);
		else it->second = entry.second;
	}
	return ObjectType(std::move(shape), unknown_);
}

ObjectType object(ObjectType::Shape shape) { return ObjectType(std::move(shape)); }

Type boolean() {
	return Type([](const Json* data, const Json& path, Context& ctx) -> Parsed {
		if (!data || !data->is_boolean()) return invalid_type(ctx, path, "boolean", data);
		return {Status::Valid, *data};
	});
}

Type unknown() {
	return Type([](const Json* data, const Json&, Context&) -> Parsed {
		if (!data) return {};
		return {Status::Valid, *data};
	});
}

Type literal(Json expected) {
	return Type([expected = std::move(expected)](const Json* data, const Json& path, Context& ctx) -> Parsed {
		if (data && *data == expected) return {Status::Valid, *data};
		Json issue = Json::object();
		if (data) issue["received"] = *data;
		issue["code"] = "invalid_literal";
		issue["expected"] = expected;
		add_issue(ctx, std::move(issue), path, "Invalid literal value, expected " + lapilli::json::stringify(expected));
		return {Status::Aborted, std::nullopt};
	});
}

Type enumeration(std::vector<std::string> values) {
	return Type([values = std::move(values)](const Json* data, const Json& path, Context& ctx) -> Parsed {
		const auto expected = quoted_list(values, " | ");
		if (!data || !data->is_string()) {
			const auto received = received_type(data);
			add_issue(ctx, Json{{"expected", expected}, {"received", received}, {"code", "invalid_type"}}, path,
				received == "undefined" ? "Required" : "Expected " + expected + ", received " + received);
			return {Status::Aborted, std::nullopt};
		}
		const auto text = data->get<std::string>();
		if (std::find(values.begin(), values.end(), text) != values.end()) return {Status::Valid, *data};
		add_issue(ctx, Json{{"received", text}, {"code", "invalid_enum_value"}, {"options", values}}, path,
			"Invalid enum value. Expected " + expected + ", received '" + text + "'");
		return {Status::Aborted, std::nullopt};
	});
}

Type array(Type item, std::optional<std::size_t> min, std::optional<std::size_t> max) {
	return Type([item = std::move(item), min, max](const Json* data, const Json& path, Context& ctx) -> Parsed {
		if (!data || !data->is_array()) return invalid_type(ctx, path, "array", data);
		Status status = Status::Valid;
		if (min && data->size() < *min) {
			add_issue(ctx, size_issue(true, *min, "array", false, std::nullopt), path);
			status = Status::Dirty;
		}
		if (max && data->size() > *max) {
			add_issue(ctx, size_issue(false, *max, "array", false, std::nullopt), path);
			status = Status::Dirty;
		}
		Json out = Json::array();
		for (std::size_t i = 0; i < data->size(); ++i) {
			auto parsed = item.run(&(*data)[i], path_with(path, i), ctx);
			if (parsed.status == Status::Aborted) status = Status::Aborted;
			else if (parsed.status == Status::Dirty && status == Status::Valid) status = Status::Dirty;
			out.push_back(parsed.value ? std::move(*parsed.value) : Json(nullptr));
		}
		if (status == Status::Aborted) return {status, std::nullopt};
		return {status, std::move(out)};
	});
}

Type record(Type value) {
	return Type([value = std::move(value)](const Json* data, const Json& path, Context& ctx) -> Parsed {
		if (!data || !data->is_object()) return invalid_type(ctx, path, "object", data);
		Status status = Status::Valid;
		Json out = Json::object();
		for (const auto& [name, item] : data->items()) {
			auto parsed = value.run(&item, path_with(path, name), ctx);
			if (parsed.status == Status::Aborted) status = Status::Aborted;
			else if (parsed.status == Status::Dirty && status == Status::Valid) status = Status::Dirty;
			if (parsed.value) out[name] = std::move(*parsed.value);
		}
		if (status == Status::Aborted) return {status, std::nullopt};
		return {status, std::move(out)};
	});
}

Type any_of(std::vector<Type> options) {
	return Type([options = std::move(options)](const Json* data, const Json& path, Context& ctx) -> Parsed {
		std::optional<std::pair<Parsed, std::vector<Json>>> dirty;
		Json errors = Json::array();
		for (const auto& option : options) {
			Context child;
			auto parsed = option.run(data, path, child);
			if (parsed.status == Status::Valid) return parsed;
			if (parsed.status == Status::Dirty && !dirty) dirty = std::pair(parsed, child.issues);
			if (!child.issues.empty()) errors.push_back(Json{{"issues", child.issues}, {"name", "ZodError"}});
		}
		if (dirty) {
			for (auto& issue : dirty->second) ctx.issues.push_back(std::move(issue));
			return std::move(dirty->first);
		}
		add_issue(ctx, Json{{"code", "invalid_union"}, {"unionErrors", std::move(errors)}}, path, "Invalid input");
		return {Status::Aborted, std::nullopt};
	});
}

Type discriminated_union(std::string discriminator, std::vector<std::pair<std::string, Type>> options) {
	return Type([discriminator = std::move(discriminator), options = std::move(options)](const Json* data, const Json& path, Context& ctx) -> Parsed {
		if (!data || !data->is_object()) return invalid_type(ctx, path, "object", data);
		const auto it = data->find(discriminator);
		if (it != data->end() && it->is_string()) {
			const auto value = it->get<std::string>();
			for (const auto& [name, type] : options) {
				if (name == value) return type.run(data, path, ctx);
			}
		}
		std::vector<std::string> names;
		for (const auto& [name, type] : options) names.push_back(name);
		add_issue(ctx, Json{{"code", "invalid_union_discriminator"}, {"options", names}, {"path", Json::array({discriminator})}}, path,
			"Invalid discriminator value. Expected " + quoted_list(names, " | "));
		return {Status::Aborted, std::nullopt};
	});
}

} // namespace concordia::http::zod
