// Domain: taskflow
// 指示者の受け渡し (TS 版 actio-acting-for.ts の写し)。説明は acting_for.hpp。
#include "actio/acting_for.hpp"

#include <regex>

namespace concordia::actio {

namespace {
//範囲が置かれているか・その指示者
thread_local bool tl_set = false;
thread_local std::optional<Requester> tl_requester;
} // namespace

ActingForScope::ActingForScope(std::optional<Requester> requester) : previous_(tl_requester), had_previous_(tl_set) {
	tl_requester = std::move(requester);
	tl_set = true;
}

ActingForScope::~ActingForScope() {
	tl_requester = std::move(previous_);
	tl_set = had_previous_;
}

lapilli::http::Headers acting_for_headers() {
	static const std::regex user_id("^[A-Za-z0-9_-]{1,64}$");
	if (!tl_set || !tl_requester || !std::regex_match(tl_requester->user_id, user_id)) return {};
	return {{kActingForHeader, tl_requester->platform + ":" + tl_requester->user_id}};
}

} // namespace concordia::actio
