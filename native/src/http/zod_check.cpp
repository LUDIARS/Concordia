// Domain: http-interface
#include "http/zod_check.hpp"

namespace concordia::http::zod {

std::string zod_type(const Json& value) {
	if (value.is_null()) return "null";
	if (value.is_boolean()) return "boolean";
	if (value.is_number()) return "number";
	if (value.is_string()) return "string";
	if (value.is_array()) return "array";
	return "object";
}

void Issues::field(const std::string& name, std::string message) {
	for (auto& [key, messages] : fields) {
		if (key == name) {
			messages.push_back(std::move(message));
			return;
		}
	}
	fields.push_back({name, {std::move(message)}});
}

lapilli::http::ServerResponse Issues::response() const {
	Json detail = Json::object();
	detail["formErrors"] = form;
	Json field_errors = Json::object();
	for (const auto& [key, messages] : fields) field_errors[key] = messages;
	detail["fieldErrors"] = std::move(field_errors);
	Json body = Json::object();
	body["error"] = "invalid_body";
	body["detail"] = std::move(detail);
	return lapilli::http::ServerResponse::json(400, lapilli::json::stringify(body));
}

//UTF-16 の長さ (zod の length は JS の string.length)
std::size_t js_length(std::string_view text) {
	std::size_t units = 0;
	for (std::size_t i = 0; i < text.size();) {
		const auto c = static_cast<unsigned char>(text[i]);
		const std::size_t width = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
		units += width == 4 ? 2 : 1;
		i += width;
	}
	return units;
}

std::string js_trim(std::string_view text) {
	//zod の .trim() は String#trim。ASCII の空白と NBSP・全角空白など主なものを落とす
	auto is_space_at = [&text](std::size_t at, bool forward) -> std::size_t {
		static const std::vector<std::string_view> wide = {"\xC2\xA0", "\xE3\x80\x80", "\xEF\xBB\xBF", "\xE2\x80\xA8", "\xE2\x80\xA9"};
		if (forward) {
			const char c = text[at];
			if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f') return 1;
			for (const auto w : wide) {
				if (text.substr(at, w.size()) == w) return w.size();
			}
		} else {
			const char c = text[at - 1];
			if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f') return 1;
			for (const auto w : wide) {
				if (at >= w.size() && text.substr(at - w.size(), w.size()) == w) return w.size();
			}
		}
		return 0;
	};
	std::size_t begin = 0;
	std::size_t end = text.size();
	while (begin < end) {
		const auto n = is_space_at(begin, true);
		if (n == 0) break;
		begin += n;
	}
	while (end > begin) {
		const auto n = is_space_at(end, false);
		if (n == 0) break;
		end -= n;
	}
	return std::string(text.substr(begin, end - begin));
}

//z.string()[.trim()].min/max。通れば値を返す
std::optional<std::string> check_string(const Json& body, const std::string& name, bool required, bool trim,
	std::optional<std::size_t> min, std::size_t max, Issues& issues) {
	const auto it = body.find(name);
	if (it == body.end()) {
		if (required) issues.field(name, "Required");
		return std::nullopt;
	}
	if (!it->is_string()) {
		issues.field(name, "Expected string, received " + zod_type(*it));
		return std::nullopt;
	}
	std::string value = it->get<std::string>();
	if (trim) value = js_trim(value);
	bool ok = true;
	if (min && js_length(value) < *min) {
		issues.field(name, "String must contain at least " + std::to_string(*min) + " character(s)");
		ok = false;
	}
	if (js_length(value) > max) {
		issues.field(name, "String must contain at most " + std::to_string(max) + " character(s)");
		ok = false;
	}
	return ok ? std::optional<std::string>(std::move(value)) : std::nullopt;
}

Json read_body(const lapilli::http::ServerRequest& request, std::size_t limit) {
	if (request.body.size() > limit) return Json(nullptr);
	auto parsed = lapilli::json::try_parse(request.body);
	return parsed ? std::move(*parsed) : Json(nullptr);
}

} // namespace concordia::http::zod
