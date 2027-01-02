// Domain: http-interface
#include "interfaces/fields.hpp"

namespace concordia::interfaces {

namespace zod = http::zod;

Field optional(Field field) {
	field.type = field.type.optional();
	field.required = false;
	return field;
}

Field nullable(Field field) {
	field.type = field.type.nullable();
	if (field.schema.contains("type") && field.schema.at("type").is_string()) field.schema["type"] = Json::array({field.schema.at("type"), "null"});
	return field;
}

Field described(Field field, const char* description) {
	field.schema["description"] = description;
	return field;
}

Field text(const char* name, std::size_t min, std::size_t max) {
	Json schema{{"type", "string"}};
	auto type = zod::string();
	if (min > 0) {
		schema["minLength"] = min;
		type = type.min(min);
	}
	if (max > 0) {
		schema["maxLength"] = max;
		type = type.max(max);
	}
	return {name, type, schema};
}

Field choice(const char* name, const std::vector<std::string>& values) { return {name, zod::enumeration(values), Json{{"type", "string"}, {"enum", values}}}; }

Field integer(const char* name, std::int64_t min, std::int64_t max) {
	return {name, zod::number().integer().min(static_cast<double>(min)).max(static_cast<double>(max)), Json{{"type", "integer"}, {"minimum", min}, {"maximum", max}}};
}

Field flag(const char* name) { return {name, zod::boolean(), Json{{"type", "boolean"}}}; }

Field texts(const char* name, std::size_t min_items, std::size_t max_items, std::size_t max_length) {
	return {name, zod::array(zod::string().min(1).max(max_length), min_items, max_items),
		Json{{"type", "array"}, {"items", Json{{"type", "string"}, {"minLength", 1}, {"maxLength", max_length}}}, {"minItems", min_items}, {"maxItems", max_items}}};
}

Field json_value(const char* name) {
	const zod::Type any([](const Json* data, const Json&, zod::detail::Context&) {
		return zod::detail::Parsed{zod::detail::Status::Valid, data == nullptr ? std::nullopt : std::optional(*data)};
	});
	return {name, any.refine([](const Json& value) { return value.is_object() || value.is_array(); }, "Expected object or array"), Json{{"type", Json::array({"object", "array"})}}};
}

Json input_schema(const std::vector<Field>& fields) {
	constexpr const char* kDialect = "http://json-schema.org/draft-07/schema#";
	if (fields.empty()) return Json{{"$schema", kDialect}, {"type", "object"}, {"properties", Json::object()}};
	Json properties = Json::object();
	Json required = Json::array();
	for (const auto& field : fields) {
		properties[field.name] = field.schema;
		if (field.required) required.push_back(field.name);
	}
	Json out{{"type", "object"}, {"properties", properties}};
	if (!required.empty()) out["required"] = required;
	out["additionalProperties"] = false;
	out["$schema"] = kDialect;
	return out;
}

namespace {

//SDK の getParseErrorMessage と同じ並べ方 (「文 at 場所」を行に分ける)
std::string issue_lines(const std::vector<Json>& issues) {
	std::string out;
	for (const auto& issue : issues) {
		std::string at;
		for (const auto& piece : issue.at("path")) {
			if (piece.is_number()) at += "[" + lapilli::json::stringify(piece) + "]";
			else at += (at.empty() ? "" : ".") + piece.get<std::string>();
		}
		if (!out.empty()) out += "\n";
		out += issue.at("message").get<std::string>() + (at.empty() ? "" : " at " + at);
	}
	return out;
}

} // namespace

std::optional<Json> checked_input(const std::vector<Field>& fields, const Json* arguments, std::string& error) {
	//入力の無い道具は object であることだけを見る
	if (fields.empty()) {
		if (arguments != nullptr && arguments->is_object()) return Json::object();
		error = "Invalid input: expected object, received " + std::string(arguments == nullptr ? "undefined" : arguments->type_name());
		return std::nullopt;
	}
	zod::ObjectType::Shape shape;
	for (const auto& field : fields) shape.emplace_back(field.name, field.type);
	auto outcome = zod::object(std::move(shape)).parse(arguments);
	if (!outcome.ok()) {
		error = issue_lines(outcome.issues);
		return std::nullopt;
	}
	return std::move(*outcome.value);
}

} // namespace concordia::interfaces
