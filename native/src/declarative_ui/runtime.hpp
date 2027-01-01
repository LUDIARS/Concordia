// Domain: declarative-ui
// @spec 宣言的UI の画面 / 6. 設定
// 組み立てと寿命。Cc の今ある入口 (http/access) を通った後に、自分の列で答える。
//   CONCORDIA_DECLARATIVE_UI=1 の時だけ作る
// Thread-safety: 作るのと stop は起動と停止の糸から。ほかはどの糸からもよい
#pragma once
#include "declarative_ui/site.hpp"

namespace concordia::declarative_ui {

class Runtime {
public:
	explicit Runtime(Service::Options options);
	~Runtime();
	Runtime(const Runtime&) = delete;
	Runtime& operator=(const Runtime&) = delete;

	void stop();
	//"/ui" の要求をここで答え、ほかは next へ渡す。runtime と access は、作った口より長く生きること
	lapilli::http::Handler wrap(const http::Access& access, lapilli::http::Handler next);

private:
	Site site_;
	http::SlowLane lane_;
};

} // namespace concordia::declarative_ui
