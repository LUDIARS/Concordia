// Domain: control-view
// @spec 管制ビューの中身
#include "control_view/board.hpp"

#include "shared/iso_time.hpp"
#include "state_mirror/envelope.hpp"

#include <algorithm>
#include <charconv>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace concordia::control_view {

namespace {

std::string text(const Json& row, const char* key) { return row.at(key).is_string() ? row.at(key).get<std::string>() : std::string(); }

std::string collection_of(const Json& stream) {
	const auto phase = text(stream, "collection");
	if (phase != "current") return phase;
	return stream.at("stale").get<bool>() ? "stale" : phase;
}

//Revisor の検査の言葉。知らない言葉を、通ったとも落ちたとも読まない
const char* test_state(const std::string& status) {
	if (status == "passed" || status == "failed" || status == "running") return status == "passed" ? "passed" : status == "failed" ? "failed" : "running";
	if (status == "skipped" || status == "pending" || status == "queued") return "unrun";
	if (status == "error" || status == "interrupted" || status == "timed_out" || status == "stalled") return "error";
	return "unknown";
}

std::optional<double> decimal(const Json& value) {
	if (!value.is_string()) return std::nullopt;
	const auto& digits = value.get_ref<const std::string&>();
	double out = 0;
	const auto* end = digits.data() + digits.size();
	const auto read = std::from_chars(digits.data(), end, out);
	return read.ec == std::errc() && read.ptr == end ? std::optional(out) : std::nullopt;
}

//審査した時と今とで違う物。片方でも分からなければ known を落とす
struct Basis {
	Json changed = Json::array();
	bool known = true;
	bool head_known = true;
	void compare(const char* name, const Json& before, const Json& now) {
		if (before.is_null() || now.is_null()) known = false;
		else if (before != now) changed.push_back(name);
	}
};
Basis basis_of(const Json& pr) {
	Basis out;
	out.compare("head", pr.at("reviewedHeadSha"), pr.at("headSha"));
	out.head_known = out.known;
	const auto& basis = pr.at("reviewBasis");
	const auto& now = pr.at("basisInForce");
	//前の審査に付いた版で、今の審査を語らない
	if (basis.is_null() || basis.at("attemptId") != pr.at("attemptId")) {
		out.known = false;
		return out;
	}
	out.compare("reviewPolicy", basis.at("reviewPolicyVersion"), now.at("reviewPolicyVersion"));
	out.compare("testDefinition", basis.at("testDefinitionVersion"), now.at("testDefinitionVersion"));
	return out;
}

struct Counted {
	Json rows = Json::array();
	Json counts{{"passed", 0}, {"failed", 0}, {"unrun", 0}, {"error", 0}, {"running", 0}, {"unknown", 0}};
	[[nodiscard]] int count(const char* state) const { return counts.at(state).get<int>(); }
};
Counted tests_of(const Json& pr) {
	Counted out;
	for (const auto& test : pr.at("tests")) {
		const auto* state = test_state(text(test, "status"));
		out.counts[state] = out.count(state) + 1;
		out.rows.push_back(Json{{"name", test.at("name")}, {"state", state}, {"durationMs", test.at("durationMs")}});
	}
	return out;
}

bool under_review(const Json& pr) { return text(pr, "checkStatus") == "queued" || text(pr, "checkStatus") == "running"; }

//検査の結果と点が、どの版の物か。Revisor は審査し直す間も前の結果を残すので、審査中の物は今の物とは限らない
const char* evidence_of(const Json& pr, const Basis& basis) {
	if (text(pr, "status") != "open") return "current";	//終わった物は、終わった時の版で読む
	if (under_review(pr) || !basis.head_known) return "unsure";
	return basis.changed.empty() ? "current" : "previous";
}

//Revisor の点は大きいほど危ない。しきい値を超えるか 100 以上なら、自動では入らない (Revisor の pr_disposition.cpp と同じ)
bool too_risky(double score, double threshold) { return score >= 100 || score > threshold; }

//上から順に見て、最初に当たった物
const char* verdict_of(const Json& pr, const Basis& basis, const Counted& tests, const std::optional<double>& score, const std::optional<double>& threshold) {
	const auto status = text(pr, "status");
	const auto check = text(pr, "checkStatus");
	if (status == "merged") return "merged";
	if (status == "closed") return "closed";
	if (under_review(pr)) return "reviewing";
	if (!basis.changed.empty()) return "version_changed";
	if (tests.count("failed") > 0) return "test_failed";
	if (check == "action_required") return "returned";
	if (check == "failed" || text(pr.at("decision"), "state") == "failed") return "review_stopped";
	//1 件でも動いていない・動かせなかった・分からない検査があれば、通ったとは言わない
	if (tests.rows.empty() || std::cmp_not_equal(tests.count("passed"), tests.rows.size()) || !basis.head_known || !score || !threshold) return "unverified";
	if (too_risky(*score, *threshold)) return "score_over";
	return "waiting_acceptance";
}

Json review_row(const Json& stream, const std::string& collection, const Json& item) {
	const auto& pr = item.at("body");
	const auto& decision = pr.at("decision");
	const auto basis = basis_of(pr);
	const auto tests = tests_of(pr);
	const auto score = decimal(decision.at("riskScore"));
	const auto threshold = decimal(decision.at("riskThreshold"));
	return Json{{"id", item.at("subject")}, {"environmentId", stream.at("environmentId")}, {"workerId", stream.at("workerId")}, {"collection", collection}, {"observedAt", stream.at("observedAt")},
		{"revision", item.at("revision")}, {"repository", pr.at("repository")}, {"number", pr.at("number")}, {"title", pr.at("title")}, {"head", pr.at("headSha")}, {"reviewedHead", pr.at("reviewedHeadSha")}, {"base", pr.at("baseRef")},
		{"verdict", verdict_of(pr, basis, tests, score, threshold)}, {"revisorPassed", text(decision, "state") == "auto_ok"}, {"changed", basis.changed}, {"basisKnown", basis.known},
		{"forecast", Json{{"score", decision.at("riskScore")}, {"threshold", decision.at("riskThreshold")}, {"over", score && threshold ? Json(too_risky(*score, *threshold)) : Json(nullptr)}}}, {"evidence", evidence_of(pr, basis)}, {"tests", tests.rows}, {"measured", tests.counts}, {"reasonCount", pr.at("reasonCount")},
		{"advisoryCount", pr.at("advisoryCount")}};
}

//並べる場所。小さいほど上
std::pair<int, int> place_of(const Json& row) {
	const auto verdict = text(row, "verdict");
	if (verdict == "merged" || verdict == "closed") return {2, 0};
	int rank = 5;
	if (verdict == "test_failed" || verdict == "returned" || verdict == "review_stopped") rank = 0;
	else if (verdict == "version_changed" || verdict == "score_over") rank = 1;
	else if (verdict == "unverified") rank = 2;
	else if (verdict == "waiting_acceptance") rank = 3;
	return {row.at("collection") == Json("current") ? 0 : 1, rank};
}

Json worker_row(const Json& stream, const std::string& collection, std::int64_t now_ms) {
	Json out{{"environmentId", stream.at("environmentId")}, {"workerId", stream.at("workerId")}, {"collection", collection}, {"observedAt", stream.at("observedAt")}, {"state", nullptr}, {"capabilities", Json::array()}};
	for (const auto& item : stream.at("items")) {
		if (!text(item, "subject").starts_with("capability/")) {
			out["state"] = item.at("body");
			continue;
		}
		auto one = item.at("body");
		//子が生きていても、Nexus が決めた期限を過ぎた能力は、今も使えるとは言わない
		const auto until = shared::parse_iso_ms(text(one, "expiresAt"));
		one["collection"] = collection == "current" && (!until || *until <= now_ms) ? "stale" : collection;
		out["capabilities"].push_back(std::move(one));
	}
	return out;
}

} // namespace

Json board(const Json& mirror, const Json& harness, std::int64_t now_ms) {
	Json out{{"synthetic", false}, {"at", shared::format_iso_ms(now_ms)}, {"mirror", nullptr}, {"workers", Json::array()}, {"reviews", Json::array()}, {"harness", harness}};
	if (mirror.is_null()) return out;
	out["mirror"] = Json::array();
	for (const auto& stream : mirror) {
		const auto collection = collection_of(stream);
		out["mirror"].push_back(Json{{"source", stream.at("source")}, {"environmentId", stream.at("environmentId")}, {"workerId", stream.at("workerId")}, {"collection", collection},
			{"clockAhead", stream.at("clockAhead")}, {"observedAt", stream.at("observedAt")}, {"receivedAt", stream.at("receivedAt")}, {"unreadable", stream.at("unreadable")}});
		if (stream.at("source") == Json(state_mirror::kWorkerSource)) out["workers"].push_back(worker_row(stream, collection, now_ms));
		if (stream.at("source") != Json(state_mirror::kRevisorSource)) continue;
		for (const auto& item : stream.at("items")) out["reviews"].push_back(review_row(stream, collection, item));
	}
	//人が見る順: 今も確かな物、最後に見えただけの物、終わった物。その中は急ぐ順、同じなら新しい順
	auto& reviews = out["reviews"].get_ref<Json::array_t&>();
	std::ranges::stable_sort(reviews, [](const Json& left, const Json& right) {
		const auto a = place_of(left);
		const auto b = place_of(right);
		return a != b ? a < b : text(left, "revision") > text(right, "revision");
	});
	return out;
}

} // namespace concordia::control_view
