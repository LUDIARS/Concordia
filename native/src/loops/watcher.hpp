// Domain: workflow-loops
// 元の台帳を決まった間隔で読み、今の写しを持ち、段の移りを loop_steps に残す (spec/feature/workflow-loops.md 第 3・4 章)。
//   - 画面と口は写しだけを読む。開くたびに Revisor や DB を読みに行かない
//   - 元の 1 つが読めなくても、ほかは進める。読めない元の物は、最後に読めた中身を「不明」として残す
//   - 元の台帳へは書かない。ワークフローを止める・進める口も無い
// Thread-safety: thread-safe。refresh は元ごとに 1 本の糸から呼ぶ。元の読み取りは鍵の外で呼ぶ。
#pragma once
#include "loops/model.hpp"
#include "loops/step_store.hpp"

#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace concordia::loops {

//記録と合わせた 1 件
struct Tracked {
	Item item;
	std::int64_t lap = 0;
	std::optional<std::int64_t> entered_at;	//この段か周に入った時刻
	bool entered_exactly = false;	//false は「この時刻には、もうこの段にいた」
	bool lap_counted_here = false;	//元の台帳が数えていないので、記録から数えた周
};

struct Seen {
	bool used = false;	//その機能の表か口がある
	bool readable = true;
	std::int64_t read_at = 0;	//最後に読めた時刻。0 は、まだ読んでいない
	std::vector<Tracked> items;	//まわる物
	Counts counts;	//通り抜ける物
};
using Snapshot = std::map<std::string, Seen, std::less<>>;	//ワークフローの ID → 写し

class Watcher {
public:
	//nullopt は、その機能を使っていない。読めなければ例外
	using ItemReader = std::function<std::optional<std::vector<Item>>(std::int64_t now_ms)>;
	using CountReader = std::function<std::optional<Counts>(std::int64_t now_ms)>;

	Watcher(StepStore& steps, std::function<std::int64_t()> now_ms, std::function<void(const std::string&)> log);

	void refresh_items(const Workflow& workflow, const ItemReader& read);
	void refresh_counts(const Workflow& workflow, const CountReader& read);
	[[nodiscard]] Snapshot snapshot() const;

private:
	std::vector<Tracked> track(const Workflow& workflow, std::vector<Item> items, std::int64_t now_ms);
	void unreadable(const Workflow& workflow, const std::string& reason);
	void put(const Workflow& workflow, Seen seen);

	StepStore& steps_;
	std::function<std::int64_t()> now_ms_;
	std::function<void(const std::string&)> log_;
	mutable std::mutex mutex_;
	Snapshot seen_;
};

} // namespace concordia::loops
