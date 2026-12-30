// Domain: nexus-intake
// 各自の Nexus の設定を、持ち主が Cc のカードで認める所 (計画の決定 90、spec/feature/nexus-cc-settings.md)。
//   - 認められるのは、その拠点の持ち主 (CONCORDIA_NEXUS_OWNERS) だけ。対応の無い拠点は、だれも認められない
//   - カードは拠点ごとに 1 枚。中身が変われば前のカードを閉じて出し直す。中身の全部は view_json が持ち、カードには件数だけを書く
// Thread-safety: thread-safe (正本とカードを続けて直す所は mutex_ の中)。再入: カードの知らせから呼び返さない。
#pragma once
#include "control_cards/repository.hpp"
#include "nexus/machine_view.hpp"
#include "nexus/settings_store.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::nexus {

inline constexpr std::string_view kSettingsCardPrefix = "nexus-settings:";	//後ろに拠点 ID

struct SettingsApprovalDeps {
	control_cards::ControlCardRepository* cards = nullptr;	//無ければカードを出さない (設定の画面からは認められる)
	std::map<std::string, std::string> owners;	//拠点 ID → Cernere の利用者 ID
	std::function<std::vector<MachineSite>()> sites;	//拠点の名前。無ければ ID だけ
	std::function<std::int64_t()> now_ms;
	std::function<std::string()> new_id;
};

class SettingsApproval {
public:
	using Json = lapilli::json::Json;

	//もう持ち主でない人が認めた分は、ここで捨てる
	SettingsApproval(SettingsStore& store, SettingsApprovalDeps deps);

	//Nexus が受け取る答え
	Json receive(const std::string& site_id, const Grants& grants);
	enum class Action { Approve, Decline };
	struct Outcome {
		bool done = false;	//false は、見ていた変更がもう無いか、変わっている
		std::optional<SiteSettings> site;	//無ければ、その拠点から届いた物が無い
	};
	//owner は、呼ぶ側が確かめた持ち主
	Outcome decide(const std::string& site_id, const std::string& request_id, Action action, const std::string& owner);
	std::optional<SiteSettings> revoke(const std::string& site_id);
	void forget(const std::string& site_id);

	//その拠点のオートループを、持ち主が認めているか
	bool loop_approved(const std::string& site_id);
	[[nodiscard]] std::optional<std::string> owner_of(const std::string& site_id) const;
	std::vector<SiteSettings> list() { return store_.list(); }
	//人が見る 1 拠点の姿。認めた分と、待っている変更の全部を文で並べる
	Json view_json(const SiteSettings& site) const;

private:
	void sync_card(const SiteSettings& site);
	[[nodiscard]] std::string name_of(const std::string& site_id) const;
	std::mutex mutex_;
	SettingsStore& store_;
	SettingsApprovalDeps deps_;
};

} // namespace concordia::nexus
