// Domain: delegated-thinking
// 管制の機能のふり (tests/e2e/session_run_loop.mjs)。本物の台帳のコードで、管制と同じ DB の台帳に頼む。本物の機能から頼む場面 (feature_…) では使わない。
// 標準入力の 1 行 {"key", "prompt", "schema"?, "timeoutMs"?, "webFetchUses"?, "png"?, "aheadMs"?} ごとに ask を 1 度呼び、まだなら null、答えがあれば 1 行の JSON を書く。
// aheadMs は、頼む側の時計だけを進める (長い待ちを飛ばす)。
//   concordia_thinking_asker <DB のファイル>
#include "ai/caller.hpp"
#include "ai/work_budget.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"
#include "thinking/ledger.hpp"
#include "thinking/package.hpp"

#include <iostream>
#include <string>

using namespace concordia;

int main(int argc, char** argv) {
	if (argc != 2) return 2;
	try {
		std::int64_t ahead = 0;
		lapilli::sqlite::OpenOptions options;
		options.wal = true;
		options.busy_timeout_ms = 5000;
		//費用は、管制と同じ予算で予約する
		org::Store kept(lapilli::sqlite::Database::open(argv[1], options), ai::budget_integer_columns());
		ai::BudgetStore budget(kept, org::Clock{shared::now_ms, shared::random_uuid});
		ai::WorkBudget spending(budget, ai::default_models());
		thinking::Ledger ledger(lapilli::sqlite::Database::open(argv[1], options), {.clock = {[&ahead] { return shared::now_ms() + ahead; }, shared::random_uuid}, .open = [] { return true; }, .log = {}, .budget = &spending});
		for (std::string line; std::getline(std::cin, line);) {
			const auto ask = lapilli::json::parse(line);
			ahead = ask.value("aheadMs", std::int64_t{0});
			thinking::Work work;
			work.feature = "e2e";
			work.key = ask.at("key").get<std::string>();
			work.prompt = ask.at("prompt").get<std::string>();
			if (ask.contains("schema")) work.schema = ask.at("schema");
			work.timeout_ms = ask.value("timeoutMs", 60'000);
			work.web_fetch_uses = ask.value("webFetchUses", 0);
			if (ask.contains("png")) work.images.push_back({"image/png", ask.at("png").get<std::string>()});
			const auto reply = ledger.ask(work);
			std::cout << (reply ? lapilli::json::stringify(thinking::reply_json(*reply)) : "null") << std::endl;
		}
		return 0;
	} catch (const std::exception& error) {
		std::cerr << "concordia_thinking_asker: " << error.what() << "\n";
		return 1;
	}
}
