// Domain: runtime-orchestration
// 各自の Nexus の設定を認める機能の組み立て (計画の決定 90、spec/feature/nexus-cc-settings.md)。
// 表は DB があれば作り、読む口は旗が切でも動く。受ける口と認める口は CONCORDIA_NEXUS_SETTINGS=1 のときだけ。
// Thread-safety: 作る・connect は起動の糸から。つないだ口はどの糸からも呼べる (SettingsApproval が守る)。
#pragma once
#include "control_cards/repository.hpp"
#include "http/routes.hpp"
#include "nexus/settings_approval.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <memory>
#include <string>

namespace concordia::app {

struct NexusSettingsRuntimeDeps {
	std::function<lapilli::sqlite::Database()> open_db;	//空なら DB は無い。旗が入なら std::runtime_error
	bool enabled = false;	//CONCORDIA_NEXUS_SETTINGS=1
	bool sso = false;	//公開ホストの SSO があるか。無ければ、だれも認められない
	control_cards::ControlCardRepository* cards = nullptr;
	std::function<void(const std::string&)> log;
};

class NexusSettingsRuntime {
public:
	explicit NexusSettingsRuntime(NexusSettingsRuntimeDeps deps);

	//deps.nexus (拠点の登録簿・持ち主・時計)・deps.monitor.sites・deps.federation_sites を組み終えた後に 1 度だけ呼ぶ
	void connect(http::RouteDeps& deps);
	//その拠点のオートループを、持ち主が認めているか。旗が切なら空の関数
	[[nodiscard]] std::function<bool(const std::string&)> loop_approved() const;

private:
	NexusSettingsRuntimeDeps deps_;
	std::unique_ptr<nexus::SettingsStore> store_;
	std::unique_ptr<nexus::SettingsApproval> approval_;
};

} // namespace concordia::app
