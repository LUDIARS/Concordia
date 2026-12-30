// Domain: state-mirror
// @spec 子から受けた状態の写し
#include "state_mirror/revisor_reporter.hpp"

#include "nexus/secret_shapes.hpp"
#include "shared/iso_time.hpp"
#include "state_mirror/envelope.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <optional>
#include <utility>

namespace concordia::state_mirror {

namespace {

constexpr std::int64_t kWholeEveryMs = 60LL * 60 * 1000;	//消えた PR は、全部を読むと分かる
constexpr std::int64_t kConfirmEveryMs = 30'000;
constexpr std::int64_t kRecentMs = 30LL * 24 * 60 * 60 * 1000;	//終わった PR を写しに置く間
constexpr std::int64_t kOverlapMs = 2'000;	//updatedAfter は「より後」なので、同じ時刻の変化を落とさないように戻る
constexpr std::size_t kPartItems = 100;
constexpr std::size_t kPartBytes = kMaxEnvelope - std::size_t{16} * 1024;
constexpr std::size_t kMaxTitle = 1024;
constexpr std::size_t kMaxTestName = 400;
constexpr std::size_t kMaxTests = 200;

const Json& at(const Json& object, const char* key) {
	static const Json none = nullptr;
	return object.is_object() && object.contains(key) ? object.at(key) : none;
}
std::string text(const Json& object, const char* key) { return at(object, key).is_string() ? at(object, key).get<std::string>() : std::string(); }
Json text_or_null(const Json& object, const char* key) {
	auto out = text(object, key);
	return out.empty() ? Json(nullptr) : Json(std::move(out));
}
//Revisor は小数を文字列で運ぶ
Json decimal_or_null(const Json& object, const char* key) {
	const auto& value = at(object, key);
	if (value.is_number_integer()) return std::to_string(value.get<std::int64_t>());
	return text_or_null(object, key);
}
std::int64_t size_of(const Json& object, const char* key) { return at(object, key).is_array() ? static_cast<std::int64_t>(at(object, key).size()) : 0; }

//人が書いた文。制御文字を空白にし、文字の途中で切らない。鍵の形があれば nullopt
std::optional<std::string> plain(std::string value, std::size_t max) {
	if (value.empty() || nexus::find_secret_shape(value)) return std::nullopt;
	for (auto& each : value) {
		if (static_cast<unsigned char>(each) < 0x20 || each == 0x7f) each = ' ';
	}
	if (value.size() > max) {
		auto end = max;
		while (end > 0 && (static_cast<unsigned char>(value[end]) & 0xC0U) == 0x80U) --end;
		value.resize(end);
	}
	return value;
}

Json stages_of(const Json& record) {
	Json out = Json::array();
	const auto& stages = at(record, "reviewStages");
	if (!stages.is_object()) return out;
	for (const auto& [name, stage] : stages.items()) {
		if (at(stage, "completed") == Json(true)) out.push_back(name);
	}
	return out;
}
Json tests_of(const Json& record) {
	Json out = Json::array();
	if (!at(record, "ci").is_array()) return out;
	for (const auto& row : at(record, "ci")) {
		const auto name = text(row, "name");
		if (name.empty() || text(row, "status").empty() || out.size() == kMaxTests) continue;	//台帳の有無などの、検査でない行
		Json test{{"name", plain(name, kMaxTestName).value_or("(非表示)")}, {"status", text(row, "status")}};
		if (at(row, "durationMs").is_number_integer() && at(row, "durationMs").get<std::int64_t>() >= 0) test["durationMs"] = at(row, "durationMs");
		out.push_back(std::move(test));
	}
	return out;
}
Json basis_of(const Json& basis) {
	if (!basis.is_object()) return nullptr;
	return Json{{"attemptId", text_or_null(basis, "attemptId")}, {"headSha", text_or_null(basis, "headSha")}, {"reviewPolicyVersion", text_or_null(basis, "reviewPolicyVersion")},
		{"testDefinitionVersion", text_or_null(basis, "testDefinitionVersion")}, {"reusedStages", at(basis, "reusedStages").is_array() ? at(basis, "reusedStages") : Json::array()}};
}

} // namespace

Json local_pr_item(const Json& record) {
	const auto& decision = at(record, "decision");
	const auto& in_force = at(record, "basisInForce");
	const auto title = plain(text(record, "title"), kMaxTitle);
	Json body{{"repository", text(record, "repository")}, {"number", at(record, "number")}, {"title", title ? Json(*title) : Json(nullptr)}, {"status", text(record, "status")},
		{"checkStatus", text(record, "checkStatus")}, {"headSha", text_or_null(record, "headSha")}, {"baseRef", text_or_null(record, "baseRef")},
		{"reviewedHeadSha", text_or_null(record, "reviewedHeadSha")}, {"attemptId", text_or_null(record, "jobId")}, {"stages", stages_of(record)}, {"tests", tests_of(record)},
		{"decision", Json{{"state", text(decision, "state")}, {"riskScore", decimal_or_null(decision, "riskScore")}, {"riskThreshold", decimal_or_null(decision, "riskThreshold")}}},
		{"reasonCount", size_of(record, "reasons")}, {"advisoryCount", size_of(record, "advisories")}, {"reviewBasis", basis_of(at(record, "reviewBasis"))},
		{"basisInForce", Json{{"reviewPolicyVersion", text_or_null(in_force, "reviewPolicyVersion")}, {"decisionPolicyVersion", text_or_null(in_force, "decisionPolicyVersion")},
							 {"testDefinitionVersion", text_or_null(in_force, "testDefinitionVersion")}}}};
	Json out{{"subject", "local-pr/" + text(record, "id")}, {"revision", text(record, "updatedAt")}, {"body", std::move(body)}};
	if (const auto head = text(record, "headSha"); !head.empty()) out["subjectVersion"] = head;
	return out;
}

//全部のページ。1 つでも読めなければ、読めた分も使わない
std::expected<Json, std::string> RevisorReporter::records(const Json& query) {
	Json out = Json::array();
	Json params = query;
	params["limit"] = 100;
	for (;;) {
		const auto page = ports_.revisor(kRevisorLocalPrList, params);
		if (!page) return std::unexpected(page.error());
		if (!at(*page, "items").is_array()) return std::unexpected("Revisor's list has no items");
		for (const auto& each : page->at("items")) out.push_back(each);
		if (!at(*page, "next").is_string()) return out;
		params["cursor"] = page->at("next");
	}
}

//送った物と中身の違う物だけ
std::vector<Json> RevisorReporter::changed(const Json& records) {
	std::vector<Json> out;
	for (const auto& record : records) {
		auto item = local_pr_item(record);
		const auto subject = item.at("subject").get<std::string>();
		//1 件のせいで全部を止めない。送れなかったことは数で伝える
		if (!item_error(item).empty()) {
			unreadable_.insert(subject);
			continue;
		}
		unreadable_.erase(subject);
		latest_ = std::max(latest_, item.at("revision").get<std::string>());
		auto digest = lapilli::crypto::sha256_hex(item.dump());
		auto& before = sent_[subject];
		if (before == digest) continue;
		before = std::move(digest);
		out.push_back(std::move(item));
	}
	return out;
}

void RevisorReporter::add(const char* kind, std::int64_t observed_at, Json items, std::int64_t part, bool last) {
	Json envelope{{"schemaVersion", 1}, {"environmentId", identity_.environment_id}, {"workerId", identity_.worker_id}, {"generation", identity_.generation}, {"source", kRevisorSource}, {"epoch", epoch_},
		{"sequence", ++sequence_}, {"kind", kind}, {"observedAt", shared::format_iso_ms(observed_at)}};
	if (!unreadable_.empty()) envelope["unreadable"] = unreadable_.size();
	if (!items.is_null()) envelope["items"] = std::move(items);
	if (part != 0) {
		envelope["part"] = part;
		envelope["last"] = last;
	}
	pending_.push_back(envelope.dump());
	confirmed_at_ = observed_at;
}

namespace {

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

ReportStep RevisorReporter::flush() {
	while (!pending_.empty()) {
		const auto answer = ports_.control(pending_.front());
		if (!answer) {
			reason_ = answer.error();
			return ReportStep::ControlAway;
		}
		if (at(*answer, "accepted") == Json(true)) pending_.pop_front();
		if (at(*answer, "resync") == Json(true)) {
			whole_ = true;
			pending_.clear();
			return ReportStep::Resync;
		}
		if (at(*answer, "accepted") != Json(true)) {
			reason_ = text(*answer, "reason") + (text(*answer, "detail").empty() ? "" : ": " + text(*answer, "detail"));
			whole_ = true;
			pending_.clear();
			return ReportStep::Refused;
		}
	}
	return ReportStep::Sent;
}

//position は、読む前に受けた物。読んでいる間の変化は、次の待ちが知らせる
ReportStep RevisorReporter::read_all(const Json& position) {
	const auto observed_at = ports_.now_ms();
	Json found = Json::array();
	for (const auto& query : {Json{{"state", "open"}}, Json{{"updatedAfter", shared::format_iso_ms(observed_at - kRecentMs)}}}) {
		const auto part = records(query);
		if (!part) {
			reason_ = part.error();
			return ReportStep::SourceAway;
		}
		for (const auto& each : *part) found.push_back(each);
	}
	sent_.clear();
	unreadable_.clear();
	latest_.clear();
	epoch_ = ports_.new_epoch();
	sequence_ = 0;
	const auto parts = parts_of(changed(found));	//2 つの読み取りの両方にある物は、1 つになる
	for (std::size_t i = 0; i < parts.size(); ++i) add("snapshot", observed_at, parts[i], static_cast<std::int64_t>(i) + 1, i + 1 == parts.size());
	position_ = position;
	whole_ = false;
	whole_at_ = observed_at;
	return flush();
}

ReportStep RevisorReporter::step() {
	reason_.clear();
	if (!pending_.empty()) return flush();
	const auto whole = whole_ || ports_.now_ms() - whole_at_ >= kWholeEveryMs;
	const auto answer = ports_.revisor(kRevisorStateWait, whole ? Json::object() : position_);
	if (!answer) {
		reason_ = answer.error();
		return ReportStep::SourceAway;
	}
	const Json position{{"epoch", at(*answer, "epoch")}, {"position", at(*answer, "position")}};
	if (whole || at(*answer, "resync") == Json(true)) return read_all(position);

	const auto observed_at = ports_.now_ms();
	std::vector<Json> items;
	if (position != position_) {
		Json query = Json::object();
		if (const auto latest = shared::parse_iso_ms(latest_)) query["updatedAfter"] = shared::format_iso_ms(*latest - kOverlapMs);
		const auto found = records(query);
		if (!found) {
			reason_ = found.error();
			return ReportStep::SourceAway;
		}
		items = changed(*found);
		position_ = position;
	}
	if (!items.empty()) {
		for (auto& part : parts_of(std::move(items))) add("change", observed_at, std::move(part));
	} else if (observed_at - confirmed_at_ >= kConfirmEveryMs) {
		add("confirmed", observed_at, nullptr);
	} else {
		return ReportStep::Quiet;
	}
	return flush();
}

} // namespace concordia::state_mirror
