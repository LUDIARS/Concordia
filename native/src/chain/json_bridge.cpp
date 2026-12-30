// Domain: service-chain
#include "chain/json_bridge.hpp"

#include "ana/contract/primitives.hpp"
#include "shared/narrow.hpp"

#include <cmath>
#include <utility>

namespace concordia::chain {

portus::Json to_portus(const lapilli::Json& value) {
	if (value.is_boolean()) return portus::Json(value.get<bool>());
	if (value.is_number()) return portus::Json(value.get<double>());
	if (value.is_string()) return portus::Json(value.get<std::string>());
	if (value.is_array()) {
		auto out = portus::Json::array();
		for (const auto& item : value) out.push_back(to_portus(item));
		return out;
	}
	if (value.is_object()) {
		auto out = portus::Json::object();
		for (const auto& [key, item] : value.items()) out.set(key, to_portus(item));
		return out;
	}
	return portus::Json(nullptr);
}

lapilli::Json from_portus(const portus::Json& value) {
	if (value.is_bool()) return value.as_bool();
	if (value.is_number()) {
		const double number = value.as_number();
		if (std::trunc(number) == number && std::abs(number) <= static_cast<double>(ana::kMaxSafeInteger)) return shared::saturate_int64(number);
		return number;
	}
	if (value.is_string()) return value.as_string();
	if (value.is_array()) {
		auto out = lapilli::Json::array();
		for (const auto& item : value.items()) out.push_back(from_portus(item));
		return out;
	}
	if (value.is_object()) {
		auto out = lapilli::Json::object();
		for (const auto& [key, item] : value.members()) out[key] = from_portus(item);
		return out;
	}
	return nullptr;
}

} // namespace concordia::chain
