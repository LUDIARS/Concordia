// Domain: service-hub
// Hub の attention → 管制カード (DB) (計画 P2、hub-status §4)。
//  - 開く: (hub:<code>, attention の id) のカードを作る。閉じていたら開き直す
//  - 変わる: 開いたカードの表示を写す
//  - 閉じる: 続けて 2 回見えなくなった (source_resolved)、設定から消えた (service_removed)
// 起動のときは restore_hub_cards で DB の開いたカードを Hub に覚え直させる (再起動で閉じ損ねないため)。
#pragma once
#include "control_cards/repository.hpp"
#include "hub/hub_board.hpp"
#include "hub/hub_config.hpp"

#include <cstdint>
#include <functional>
#include <string>

namespace concordia::hub {

inline constexpr const char* kHubSourcePrefix = "hub:";

//attention 1 件をカードの出所の 1 件にする
control_cards::CardSourceItem to_card_item(const std::string& service_code, const Attention& attention);

class DbCardSink final : public CardSink {
public:
	using Clock = std::function<std::int64_t()>;
	using IdGen = std::function<std::string()>;
	using Log = std::function<void(const std::string&)>;

	DbCardSink(control_cards::ControlCardRepository& repo, Clock clock, IdGen id, Log log);
	//DB に書けなかったときは記録して続ける (Hub の読み取りは止めない)
	void apply(const CardEvent& event) override;

private:
	control_cards::ControlCardRepository& repo_;
	Clock clock_;
	IdGen id_;
	Log log_;
};

struct RestoreResult {
	std::size_t restored = 0;
	std::size_t closed = 0;
};

//DB に開いたまま残っている Hub のカードを board に覚え直させる。設定に無いサービスのカードは閉じる (service_removed)
RestoreResult restore_hub_cards(HubBoard& board, control_cards::ControlCardRepository& repo, std::int64_t now);

} // namespace concordia::hub
