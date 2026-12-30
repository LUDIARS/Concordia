// Domain: worker-gate
// どのワーカーに、どの拠点の仕事を任せるか (spec/feature/worker-gate.md 第 3 章)。管制が正本。
// ワーカーの鍵・権限・失効は持たない (正本は authority.hpp の向こう)。
// Thread-safety: thread-safe。DB を使えなければ throw する
#pragma once
#include "org/store.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>

namespace concordia::worker_gate {

class Assignments {
public:
	struct Options {
		std::function<std::int64_t()> now_ms;
		std::function<bool(const std::string& site)> site_exists;	//拠点の登録簿にあり、失効していないか
		std::set<std::string> taken_names;	//ほかの道 (CONCORDIA_WORKERS) のワーカーと、その拠点
		std::set<std::string> taken_sites;
	};
	Assignments(lapilli::sqlite::Database db, Options options);

	enum class Assign { Made, InvalidName, NameTaken, InvalidSites, SiteTaken, TooMany };
	//任せる拠点を決める。同じ名前なら置き換える
	Assign assign(const std::string& worker, const std::set<std::string>& sites, const std::string& by);
	//外す。無ければ false
	bool unassign(const std::string& worker);
	bool serves(const std::string& worker, const std::string& site);
	lapilli::Json view();

private:
	void reload();

	org::Store store_;
	Options options_;
	std::mutex mutex_;
	std::map<std::string, std::set<std::string>, std::less<>> sites_;	//表の写し。書いた後に読み直す
};

} // namespace concordia::worker_gate
