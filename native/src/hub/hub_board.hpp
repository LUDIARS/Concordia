// Domain: service-hub
// Hub の表 (管制モニターに出す、サービスごとの今の状態)。
//  - 届かない・古いときは前の値を出さない (CC-HUB-INV-01)
//  - owner 付きの要件は、持ち主と管理者にだけ見せる (運用モード M7)
//  - 読み取りと表示は別スレッドから来るので、中は mutex で守る
#pragma once
#include "hub/attention_tracker.hpp"
#include "hub/display_state.hpp"
#include "hub/hub_config.hpp"
#include "hub/hub_status.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::hub {

//見る人。認証 (Cernere) は P5 でつなぐ。それまでは誰でもない人 (owner 付きは見えない)
struct Viewer {
	std::optional<std::string> user_id;
	bool is_admin = false;
};

bool can_see(const Viewer& viewer, const std::optional<std::string>& owner);

//カードの開け閉めを受ける口。P2 で管制カード (DB) につなぐ
class CardSink {
public:
	virtual ~CardSink() = default;
	virtual void apply(const CardEvent& event) = 0;
};

class NullCardSink final : public CardSink {
public:
	void apply(const CardEvent&) override {}
};

//1 回の読み取りの結果
struct ReadOutcome {
	//型に合った応答。nullopt は届かない
	std::optional<HubStatus> status;
	//届かないときの短い理由 ("timeout", "http 500", "invalid: metrics[0].key" など)。値・本文は入れない
	std::string error;
};

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: CardSink は鍵を外してから呼ぶので、そこから呼び返してよい
class HubBoard {
public:
	HubBoard(const HubConfig& config, CardSink& cards);

	//読み取り 1 回分を反映し、起きたカードの開け閉めを返す (CardSink にも渡す)
	std::vector<CardEvent> record(const std::string& service_code, ReadOutcome outcome, std::int64_t now_ms);

	//見る人に合わせた表 (GET /v1/hub/services の応答)
	[[nodiscard]] lapilli::Json snapshot(const Viewer& viewer, std::int64_t now_ms) const;

	struct Sight {
		std::string code;
		std::string name;
		DisplayState state = DisplayState::unknown;
	};
	//全部のサービスの様子だけ。まだ 1 度も読んでいない物は入れない
	[[nodiscard]] std::vector<Sight> sights(std::int64_t now_ms) const;
	[[nodiscard]] DisplayState display_state(const std::string& service_code, std::int64_t now_ms) const;
	[[nodiscard]] std::vector<OpenCard> open_cards() const;

	//起動のとき、DB に開いたまま残っていたカードを覚え直す。設定に無いサービスなら false
	bool seed(const std::string& service_code, const Attention& attention);

private:
	struct Row {
		HubServiceConfig service;
		std::optional<HubStatus> last;
		std::string error;
		std::optional<std::int64_t> last_read_ms;
	};

	std::int64_t interval_ms_;
	CardSink& cards_;
	mutable std::mutex mutex_;
	std::vector<Row> rows_;
	AttentionTracker tracker_;
};

} // namespace concordia::hub
