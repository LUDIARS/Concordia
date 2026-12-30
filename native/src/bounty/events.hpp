// Domain: bug-bounty
// バグバウンティの企画 (TS 版 src/bounty/event-{policy,service}.ts。計画の決定 64、P9)。
// 企画は受付の条件ではない: 当たらない報告は企画なしで受け付け、指定した企画が当たらないときだけ断る。
// Thread-safety: thread-safe
#pragma once
#include "bounty/store.hpp"

#include <functional>

namespace concordia::bounty {

inline constexpr std::size_t kMaxEventTitle = 100;
inline constexpr std::size_t kMaxEventGuidance = 1000;
inline constexpr std::size_t kMaxEventProjects = 50;
const std::vector<std::string>& event_channels();	//受付口 (discord・session・cocoiru)

const char* event_phase(const Event& event, std::int64_t now);	//scheduled・open・ended
//開催中で対象に当たる企画のうち、早く終わる物。wanted が当たらなければ event_not_applicable
std::optional<Event> match_event(const std::vector<Event>& events, const std::optional<Project>& project, const std::string& platform, const std::optional<std::string>& wanted,
	std::int64_t now);

//作る・変える欄。無い欄は今の値のまま
struct EventDraft {
	std::optional<std::string> title;
	std::optional<std::int64_t> starts_at;
	std::optional<std::int64_t> ends_at;
	std::optional<std::vector<std::string>> projects;
	std::optional<std::vector<std::string>> channels;
	std::optional<std::string> guidance;
};
EventFields check_draft(const EventDraft& draft, const std::optional<Event>& current, const std::vector<std::string>& registered, std::int64_t now);

class EventService {
public:
	EventService(Store& store, std::function<std::vector<Project>()> projects) : store_(store), projects_(std::move(projects)) {}
	//口が返す形。断りは BountyError
	std::vector<Json> list();
	Json create(const EventDraft& draft, const std::string& actor);
	Json update(const std::string& id, const EventDraft& draft);
	Json end_early(const std::string& id, const std::string& actor);

private:
	std::vector<std::string> registered() const;
	Event existing(const std::string& id);
	Store& store_;
	std::function<std::vector<Project>()> projects_;
};

} // namespace concordia::bounty
