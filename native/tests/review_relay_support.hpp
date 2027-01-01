// Domain: review-relay
// 審査の頼みのテストで使う部品: 捨てる DB の台帳と、頼みの本文。
#pragma once
#include "review_relay/ledger.hpp"
#include "settings_support.hpp"

#include <lapilli/test/check.hpp>

#include <atomic>
#include <cstdint>
#include <memory>
#include <set>
#include <string>

namespace concordia::test {

inline constexpr std::int64_t kReviewStart = 1'798'600'000'000;
inline const std::string kHeadA(40, 'a');
inline const std::string kHeadB(40, 'b');

inline Json submit_order(const std::string& worker, const std::string& key = "order-0001") {
	return {{"worker", worker}, {"kind", "submit"}, {"idempotencyKey", key}, {"ask", {{"repository", "Example/Free"}, {"headRef", "feat/ready"}, {"title", "準備を直す"}, {"body", "## 目的\n直す"}}}};
}
inline Json review_order(const std::string& worker, const std::string& id, const std::string& head, const std::string& key = "order-0002") {
	return {{"worker", worker}, {"kind", "review"}, {"idempotencyKey", key}, {"ask", {{"localPrId", id}, {"headSha", head}}}};
}

struct ReviewDesk {
	TempDb files;
	std::atomic<std::int64_t> now = kReviewStart;
	std::atomic<int> ids = 0;
	std::set<std::string> trusted;
	std::unique_ptr<review_relay::Ledger> ledger;

	explicit ReviewDesk(std::set<std::string> workers) : trusted(std::move(workers)) { restart(); }
	void restart() {
		ledger.reset();
		ledger = std::make_unique<review_relay::Ledger>(files.open(), review_relay::Ledger::Options{.clock = {[this] { return now.load(); }, [this] {
			const auto text = std::to_string(++ids);
			return "00000000-0000-4000-8000-" + std::string(12 - text.size(), '0') + text;
		}}, .trusted = [this](const std::string& worker) { return trusted.contains(worker); }, .log = {}});
	}
	//置いた頼みの番号
	std::string placed(const Json& body) {
		const auto out = ledger->order(body, "user-1");
		LAPILLI_CHECK_EQ(out.status, 202);
		return out.body.at("order").at("id").get<std::string>();
	}
	review_relay::Answer say(const std::string& worker, const std::string& op, const std::string& id = "", const Json& more = Json::object()) {
		auto body = more;
		body["contract"] = review_relay::kContract;
		body["op"] = op;
		if (!id.empty()) body["id"] = id;
		return ledger->answer(worker, body.dump());
	}
	std::string state(const std::string& id) { return ledger->find(id)->at("state").get<std::string>(); }
	std::string outcome(const std::string& id) {
		const auto order = *ledger->find(id);
		return order.at("outcome").is_null() ? std::string() : order.at("outcome").get<std::string>();
	}
};

} // namespace concordia::test
