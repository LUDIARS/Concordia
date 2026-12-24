// Domain: service-hub
// attention → 管制カードの開け閉め (hub-status §4)。
//  - (サービスの code, attention の id) の組でカードを 1 枚。出所は hub:<code>
//  - 届いて新しい読み取りで、続けて 2 回見えなかったカードを閉じる
//  - 届かない・古い読み取りでは何もしない (observe を呼ばない)
#pragma once
#include "hub/hub_status.hpp"

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace concordia::hub {

inline constexpr int kCloseAfterMissingReads = 2;

struct CardEvent {
	enum class Kind { open, update, close };
	Kind kind = Kind::open;
	std::string service_code;
	//close のときは最後に見えた内容
	Attention attention;
	//close のときの理由 (見えなくなった / 設定から消えた)
	std::string close_reason = "source_resolved";

	[[nodiscard]] std::string source_kind() const { return "hub:" + service_code; }
};

struct OpenCard {
	std::string service_code;
	Attention attention;
	int missing_reads = 0;
};

class AttentionTracker {
public:
	//届いて新しい (stale でない) 読み取り 1 回分を渡す。起きた開け閉めを返す
	std::vector<CardEvent> observe(const std::string& service_code, const std::vector<Attention>& items);

	//今開いているカード
	[[nodiscard]] std::vector<OpenCard> open_cards() const;
	[[nodiscard]] std::vector<OpenCard> open_cards(const std::string& service_code) const;

	//前に開いていたカード (DB に残っていたもの) を、開け閉めを起こさずに覚え直す (起動のとき)
	void seed(const std::string& service_code, const Attention& attention);

	//設定から消えたサービスのカードを閉じる
	std::vector<CardEvent> forget_service(const std::string& service_code);

private:
	std::map<std::pair<std::string, std::string>, OpenCard> open_;
};

} // namespace concordia::hub
