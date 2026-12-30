// Domain: state-mirror
// @spec 子から受けた状態の写し
#include "state_mirror/outbox.hpp"

#include "shared/iso_time.hpp"
#include "state_mirror/envelope.hpp"

#include <utility>

namespace concordia::state_mirror {

namespace {

constexpr std::size_t kPartItems = 100;
constexpr std::size_t kPartBytes = kMaxEnvelope - std::size_t{16} * 1024;

const Json& at(const Json& object, const char* key) {
	static const Json none = nullptr;
	return object.is_object() && object.contains(key) ? object.at(key) : none;
}
std::string text(const Json& object, const char* key) { return at(object, key).is_string() ? at(object, key).get<std::string>() : std::string(); }

//1 つの封筒に入る大きさずつに分ける。空でも 1 つ
std::vector<Json> parts_of(std::vector<Json> items) {
	std::vector<Json> out{Json::array()};
	std::size_t bytes = 0;
	for (auto& item : items) {
		const auto size = item.dump().size() + 1;
		if (!out.back().empty() && (out.back().size() == kPartItems || bytes + size > kPartBytes)) {
			out.push_back(Json::array());
			bytes = 0;
		}
		bytes += size;
		out.back().push_back(std::move(item));
	}
	return out;
}

} // namespace

void Outbox::add(const char* kind, std::int64_t observed_at, Json items, std::size_t unreadable, std::int64_t part, bool last) {
	Json envelope{{"schemaVersion", 1}, {"environmentId", self_.environment_id}, {"workerId", self_.worker_id}, {"generation", self_.generation}, {"source", source_}, {"epoch", epoch_},
		{"sequence", ++sequence_}, {"kind", kind}, {"observedAt", shared::format_iso_ms(observed_at)}};
	if (unreadable != 0) envelope["unreadable"] = unreadable;
	if (!items.is_null()) envelope["items"] = std::move(items);
	if (part != 0) {
		envelope["part"] = part;
		envelope["last"] = last;
	}
	pending_.push_back(envelope.dump());
	observed_at_ = observed_at;
}

void Outbox::restart(std::string epoch, std::int64_t observed_at, std::vector<Json> items, std::size_t unreadable) {
	pending_.clear();
	epoch_ = std::move(epoch);
	sequence_ = 0;
	whole_ = false;
	whole_at_ = observed_at;
	auto parts = parts_of(std::move(items));
	for (std::size_t i = 0; i < parts.size(); ++i) add("snapshot", observed_at, std::move(parts[i]), unreadable, static_cast<std::int64_t>(i) + 1, i + 1 == parts.size());
}

void Outbox::change(std::int64_t observed_at, std::vector<Json> items, std::size_t unreadable) {
	for (auto& part : parts_of(std::move(items))) add("change", observed_at, std::move(part), unreadable);
}

ReportStep Outbox::flush(std::string& reason) {
	while (!pending_.empty()) {
		const auto answer = put_(pending_.front());
		if (!answer) {
			reason = answer.error();
			return ReportStep::ControlAway;
		}
		const bool accepted = at(*answer, "accepted") == Json(true);
		if (accepted) pending_.pop_front();
		if (accepted && at(*answer, "resync") != Json(true)) continue;
		whole_ = true;
		pending_.clear();
		if (at(*answer, "resync") == Json(true)) return ReportStep::Resync;
		reason = text(*answer, "reason") + (text(*answer, "detail").empty() ? "" : ": " + text(*answer, "detail"));
		return ReportStep::Refused;
	}
	return ReportStep::Sent;
}

} // namespace concordia::state_mirror
