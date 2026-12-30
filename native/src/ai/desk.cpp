// Domain: org-key-budget
#include "ai/desk.hpp"

namespace concordia::ai {

namespace {

constexpr unsigned kThreads = 4;
constexpr std::size_t kQueueLimit = 1000;
constexpr std::int64_t kKeepMs = 60 * 60'000;

Reply failed(std::string reason) {
	Reply out;
	out.reason = std::move(reason);
	return out;
}

} // namespace

Reply CallerDesk::think(const thinking::Work& work) {
	Request request;
	static_cast<thinking::Work&>(request) = work;
	try {
		return caller_.call(request);
	} catch (const std::exception&) {
		return failed("internal");	//理由の文は中身を含みうるので残さない
	}
}

void CallerDesk::drop_unclaimed() {
	const auto oldest = now_ms_() - kKeepMs;
	std::erase_if(entries_, [&](const auto& item) { return item.second.reply && item.second.done_at < oldest; });
}

std::optional<Reply> CallerDesk::ask(const thinking::Work& work) {
	//使えないときの call は、何も呼ばずにすぐ返る
	if (caller_.unavailable()) return think(work);
	const std::lock_guard lock(mutex_);
	const Key key{work.feature, work.key};
	if (const auto found = entries_.find(key); found != entries_.end()) {
		if (!found->second.reply) return std::nullopt;
		auto reply = std::move(*found->second.reply);
		entries_.erase(found);
		return reply;
	}
	if (stopping_) return failed("stopping");
	drop_unclaimed();
	auto& lane = lanes_[work.feature];
	if (!lane) lane = std::make_unique<http::SlowLane>(kThreads, kQueueLimit);
	const bool queued = lane->post([this, key, work] {
		auto reply = think(work);
		const std::lock_guard done(mutex_);
		entries_[key] = {std::move(reply), now_ms_()};
	});
	if (!queued) return failed("busy");
	entries_.try_emplace(key);
	return std::nullopt;
}

void CallerDesk::stop() {
	caller_.stop();
	{
		const std::lock_guard lock(mutex_);
		stopping_ = true;
	}
	//stopping_ の後は lanes_ が増えない。仕事は mutex_ を取るので、持ったまま待たない
	for (const auto& [feature, lane] : lanes_) lane->stop();
}

} // namespace concordia::ai
