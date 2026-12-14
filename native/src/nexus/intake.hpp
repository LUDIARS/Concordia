// Nexus → Cc の観測とカードの受け口の中身 (spec/feature/nexus-cc-intake.md)。
// 本文の読み取り (形が違えば理由付きで断る)、観測の写し (メモリ)、カードを管制カードへ写す同期。
// 出所が正本 (CC-V5-INV-02): カードの開け閉めは Nexus の報告に従い、Cc からは閉じない。
#pragma once
#include "control_cards/repository.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::nexus {

inline constexpr std::string_view kCardSourcePrefix = "nexus-judgment:";
inline constexpr std::string_view kUnmappedOwnerPrefix = "nexus-site:";
inline constexpr std::int64_t kStaleAfterMs = 15LL * 60 * 1000;
inline constexpr std::int64_t kForgetAfterMs = 24LL * 60 * 60 * 1000;

struct Observation {
	std::string event_id;
	std::string provider;
	std::string environment;	//pc / cloud / unknown
	std::string native_session_id;	//走行 ID
	std::string observed_at;
	std::int64_t revision = 0;
	std::string state;	//active / idle / waiting / ended / archived / unknown
	std::string lictor;	//unknown / connected / disconnected
	std::optional<std::string> project_key;
	std::vector<std::string> task_keys;
	std::optional<std::string> pr_url;
};

struct ObservationReport {
	std::string snapshot_id;
	bool complete = false;
	std::string observed_at;
	std::vector<Observation> observations;
};

struct NexusCard {
	std::string card_id;
	std::string run_id;
	control_cards::CardKind kind = control_cards::CardKind::human_judgment;
	std::string summary;
	std::optional<std::string> human_action;
	std::optional<std::string> project_key;
	std::int64_t raised_at_ms = 0;
};

struct CardReport {
	bool complete = false;
	std::vector<NexusCard> cards;
};

template <class T>
struct Parsed {
	std::optional<T> value;
	std::string error;	//value が無いときの理由 (英語の 1 行)
};

Parsed<ObservationReport> parse_observation_report(std::string_view body);
Parsed<CardReport> parse_card_report(std::string_view body);

//拠点ごとの観測の写し。どの糸から呼んでもよい
class ObservationStore {
public:
	struct ApplyResult {
		std::size_t accepted = 0;
		std::size_t ignored = 0;	//revision が今より古い
		std::size_t removed = 0;	//complete の一覧に無かった
	};
	struct Entry {
		Observation observation;
		std::int64_t received_at_ms = 0;
	};
	struct SiteView {
		std::string site_id;
		std::vector<Entry> entries;
	};

	ApplyResult apply(const std::string& site_id, const ObservationReport& report, std::int64_t now_ms);
	//24 時間より前に受けたものを捨ててから返す (拠点 ID・走行 ID の順)
	std::vector<SiteView> view(std::int64_t now_ms);
	void forget(const std::string& site_id);

private:
	std::mutex mutex_;
	std::map<std::string, std::map<std::string, Entry>> sites_;
};

//CONCORDIA_NEXUS_OWNERS: "拠点ID=利用者ID" をカンマ区切り。形が違えば std::invalid_argument
std::map<std::string, std::string> parse_nexus_owners(std::string_view text);
//対応が無ければ nexus-site:<拠点 ID> (管理者だけが見られる)
std::string owner_for(const std::map<std::string, std::string>& owners, const std::string& site_id);

struct CardSyncResult {
	std::size_t opened = 0;
	std::size_t refreshed = 0;
	std::size_t closed = 0;
};

CardSyncResult sync_cards(control_cards::ControlCardRepository& repo, const std::string& site_id, const std::string& owner,
	const CardReport& report, std::int64_t now_ms, const std::function<std::string()>& new_id);

} // namespace concordia::nexus
