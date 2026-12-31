// Domain: worker-gate
// トークンを出す時に人が選ぶ、拠点の取り次ぎとは別に任せる物。既定はどれも任せない。入れ替えても変わらない
#pragma once
#include <string>

namespace concordia::worker_gate {

struct Trust {
	bool thinking = false;	//考える仕事 (チームの投稿や記事が、その環境の Nexus に渡る)
	bool reviews = false;	//審査の頼み (管制の画面の人の頼みを、その環境の Revisor に、その PC の鍵で渡す)
	std::string loop_site;	//オートループ。だれの Nexus かを決める拠点 1 つで、任せた拠点の中から選ぶ。空なら任せない
};

} // namespace concordia::worker_gate
