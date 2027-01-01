// Domain: custom-frontend
// @spec カスタマイズドフロントエンド / 8. 設定
// 組み立てと寿命。登録簿・読む所・専用の口・Cc の側の画面を持つ。
// Thread-safety: 作る・start・stop は起動と停止の糸から。ほかはどの糸からもよい
#pragma once
#include "custom_frontend/config.hpp"
#include "custom_frontend/screens.hpp"

#include <functional>
#include <string>

namespace concordia::custom_frontend {

class Runtime {
public:
	struct Parts {
		std::string public_host;	//Cc の画面の公開ホスト (Cernere のログインが守る)
		Dispatch dispatch;	//今ある口。stop まで生かす
		WorkflowPort workflows;	//運営エンジンを動かしていなければ空
		bool loops_page = false;
		bool operations_page = false;
		bool joins_page = false;
		std::chrono::milliseconds push_every{5'000};
		org::Clock clock;
		std::function<void(const std::string&)> log;
	};
	Runtime(lapilli::sqlite::Database db, const FrontConfig& config, Parts parts);
	~Runtime();
	Runtime(const Runtime&) = delete;
	Runtime& operator=(const Runtime&) = delete;

	std::uint16_t start();
	void stop();
	//Cc の側の画面の要求をここで答え、ほかは next へ渡す。runtime と access は、作った口より長く生きること
	lapilli::http::Handler wrap(const http::Access& access, lapilli::http::Handler next);

	Book& book() { return book_; }
	Gate& gate() { return gate_; }
	Screens& screens() { return screens_; }

private:
	Book book_;
	Reader reader_;
	Service service_;
	Gate gate_;
	Screens screens_;
	http::SlowLane lane_;
	shared::Periodic sweeper_;
};

} // namespace concordia::custom_frontend
