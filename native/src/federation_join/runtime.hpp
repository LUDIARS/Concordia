// Domain: federation-join
// 組み立てと寿命。申請の控え・専用の口・人が認める画面を持ち、連合の口 (federation::FederationRuntime) に公開の入り口をつなぐ。
// Thread-safety: 作る・start・stop は起動と停止の糸から。ほかはどの糸からもよい
#pragma once
#include "federation/runtime.hpp"
#include "federation_join/config.hpp"
#include "federation_join/gate.hpp"
#include "federation_join/screens.hpp"
#include "http/slow_lane.hpp"
#include "shared/periodic.hpp"

#include <functional>
#include <string>

namespace concordia::federation_join {

class Runtime {
public:
	struct Parts {
		federation::FederationRuntime* federation = nullptr;	//まだ start していない物。stop まで生かす
		std::string public_host;	//Cc の画面の公開ホスト (Cernere のログインが守る)
		std::function<bool(const std::string& user_id)> is_owner;	//Screens::Options::is_owner
		JoinCheck check_join = {};
		std::function<void(const std::string& site_id)> disconnect;	//拠点の接続を切り、写しも片付ける (deps.federation_sites.disconnect_site)
		bool loops_page = false;
		bool operations_page = false;
		bool fronts_page = false;
		org::Clock clock;
		std::function<void(const std::string&)> log;
	};
	Runtime(lapilli::sqlite::Database db, const JoinConfig& config, Parts parts);
	~Runtime();
	Runtime(const Runtime&) = delete;
	Runtime& operator=(const Runtime&) = delete;

	std::uint16_t start();
	void stop();
	//人が認める画面の要求をここで答え、ほかは next へ渡す。runtime と access は、作った口より長く生きること
	lapilli::http::Handler wrap(const http::Access& access, lapilli::http::Handler next);

	Book& book() { return book_; }
	Gate& gate() { return gate_; }
	Screens& screens() { return screens_; }
	void sweep();

private:
	std::function<void(const std::string&)> disconnect_;
	Book book_;
	Gate gate_;
	Screens screens_;
	http::SlowLane lane_;
	shared::Periodic sweeper_;
};

} // namespace concordia::federation_join
