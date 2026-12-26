// Domain: auto-loop
// オートループの状況 (TS 版 src/auto-loop/{status,status-policy}.ts の写し)。
//   - 件数は、作業 1 つにつき 1 度だけ数える。カテゴリはラベルごとに 1 度
//   - Actio の一覧は裏で読み、口は待たせない。まだ無ければ loading、読めなければ前の値のまま stale (CC-AL-INV-10)
// Thread-safety: 純関数と、thread-safe な Snapshot。
#pragma once
#include "auto_loop/store.hpp"

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::auto_loop {

enum class Bucket { Waiting, Processing, HumanReply, ImplementedReview, Failed, TimedOut };

struct Counts {
	std::map<Bucket, std::int64_t> values;
	void add(Bucket bucket) { ++values[bucket]; }
	[[nodiscard]] Json to_json() const;
};
struct CountedTask {
	std::string reference;
	std::string project;
	std::vector<std::string> labels;
	Bucket bucket = Bucket::Waiting;
};
struct StatusCounts {
	Counts total;
	std::map<std::string, Counts> projects;
	std::map<std::string, Counts> categories;
};
std::vector<CountedTask> classify(const std::vector<Candidate>& tasks, const std::vector<LoopTask>& tracked, const Store::Scope& scope);
StatusCounts count(const std::vector<CountedTask>& items);

//読みに時間の掛かる一覧の写し。post に渡した仕事が裏で読む
template <class T>
class Snapshot {
public:
	using Post = std::function<bool(std::function<void()>)>;
	Snapshot(std::function<T()> load, Post post, std::function<std::int64_t()> now, std::function<void(const std::string&)> warn)
		: state_(std::make_shared<State>()), load_(std::move(load)), post_(std::move(post)), now_(std::move(now)), warn_(std::move(warn)) {}

	struct View {
		std::optional<T> value;
		const char* state = "loading";	//loading・ready・stale
	};
	View read() {
		bool refresh = false;
		{
			const std::lock_guard lock(state_->mutex);
			refresh = !state_->pending && now_() >= state_->next;
			if (refresh) state_->pending = true;
		}
		if (refresh && !post_([state = state_, load = load_, now = now_, warn = warn_] {
				std::optional<T> value;
				try {
					value = load();
				} catch (const std::exception& error) {
					if (warn) warn(error.what());
				}
				const std::lock_guard lock(state->mutex);
				state->failed = !value;
				if (value) state->value = std::move(value);
				state->pending = false;
				state->next = now() + kRefreshMs;
			})) {
			const std::lock_guard lock(state_->mutex);
			state_->pending = false;
		}
		const std::lock_guard lock(state_->mutex);
		return {state_->value, state_->failed ? "stale" : state_->value ? "ready" : "loading"};
	}

private:
	static constexpr std::int64_t kRefreshMs = 15'000;
	struct State {
		std::mutex mutex;
		std::optional<T> value;
		bool failed = false;
		bool pending = false;
		std::int64_t next = 0;
	};
	std::shared_ptr<State> state_;
	std::function<T()> load_;
	Post post_;
	std::function<std::int64_t()> now_;
	std::function<void(const std::string&)> warn_;
};

struct ProjectName {
	std::string code;
	std::string project;
};

struct StatusPorts {
	std::function<std::vector<ProjectName>()> projects;	//登録済みの全部
	std::function<std::vector<Candidate>()> list_tasks;
	std::function<std::vector<std::string>()> list_categories;
	std::function<int()> configured_limit;
	std::function<EffectiveState()> effective;
	Snapshot<int>::Post post;	//裏の仕事を積む
	std::function<std::int64_t()> now;
	std::function<void(const std::string&)> log;
};

class Status {
public:
	Status(Store& store, StatusPorts ports);
	//GET /v1/admin/auto-loop の本文
	Json read();
	//カテゴリがあるか。一覧がまだ読めていなければ nullopt
	std::optional<bool> has_category(const std::string& label);
	[[nodiscard]] EffectiveState effective() const { return ports_.effective(); }

private:
	Store& store_;
	StatusPorts ports_;
	Snapshot<std::vector<Candidate>> tasks_;
	Snapshot<std::vector<std::string>> categories_;
};

} // namespace concordia::auto_loop
