// Domain: declarative-ui
// @spec 宣言的UI の画面 / 2. 道
//   GET  /ui                                  外枠の HTML。値は入れない
//   GET  /ui/{page.js|declaration.js|screen.js|screen.css|cc-front.js|draws.js|cc.css}   レンダラ
//   GET  /ui/declarations.json・/ui/operations.json・/ui/planned.json     宣言と、操作の一覧と、まだ口の無い操作
//   POST /ui/v1/{connect|sync|act|close}      画面の口 (service.hpp)
// 中身は実行ファイルに入っている物だけで、データは画面の口からだけ出る。
// Thread-safety: thread-safe
#pragma once
#include "declarative_ui/service.hpp"

#include <map>
#include <string>
#include <string_view>

namespace concordia::declarative_ui {

class Site {
public:
	explicit Site(Service::Options options);

	static bool owns(std::string_view path);
	lapilli::http::ServerResponse handle(const lapilli::http::ServerRequest& request, const http::RequestContext& context);

private:
	struct File {
		std::string type;
		std::string body;
	};
	Service service_;
	std::map<std::string, File, std::less<>> files_;	//道 → 中身。作った後は変えない
};

} // namespace concordia::declarative_ui
