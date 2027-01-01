// Domain: http-interface
// @spec ワークフローのループの見える化 / 5. 口と画面
#include "web/screen_bar.hpp"

#include <array>

namespace concordia::web {

namespace {

struct Link {
	Screen screen;
	const char* href;
	const char* label;
};
constexpr std::array<Link, 5> kLinks = {{{Screen::loops, "/loops", "ループ"}, {Screen::operations, "/ana", "運営"}, {Screen::workflows, "/ana/workflows", "ワークフロー"}, {Screen::fronts, "/fronts", "個人の画面"}, {Screen::joins, "/joins", "接続の申請"}}};

} // namespace

std::string_view screen_bar_style() {
	return R"CSS(
.screens{background:var(--sheet);border-bottom:1px solid var(--line)}
.screens>div{display:flex;align-items:center;gap:20px;max-width:var(--screens-width,72rem);min-height:52px;margin:0 auto;padding:0 16px}
.screens a{display:flex;align-items:center;min-height:52px;text-decoration:none;color:var(--soft);font-size:15px;line-height:1.2;white-space:nowrap}
.screens [hidden]{display:none}
.screens .home{gap:8px;color:var(--ink);font-size:17px;font-weight:700}
.screens svg{width:24px;height:24px;flex:none;fill:none;stroke:var(--act);stroke-width:1.8;stroke-linecap:round;stroke-linejoin:round}
.screens nav{display:flex;gap:4px}
.screens nav a{padding:3px 10px 0;border-bottom:3px solid transparent}
.screens nav a:hover{color:var(--act)}
.screens nav [aria-current]{color:var(--act);border-color:var(--act);font-weight:700}
@media(max-width:400px){.screens>div{gap:8px}.screens .home span{display:none}}
)CSS";
}

std::string screen_bar(Screen current, const Screens& available) {
	std::string out = R"(<div class="screens"><div><a class="home" href="/" aria-label="Concordia"><svg viewBox="0 0 24 24" aria-hidden="true"><path d="M3 8l9-5 9 5-9 5zM3 12l9 5 9-5M3 16l9 5 9-5"/></svg><span>Concordia</span></a><nav aria-label="画面">)";
	for (const auto& link : kLinks) {
		const bool open = link.screen == current || (link.screen == Screen::loops ? available.loops : link.screen == Screen::fronts ? available.fronts : link.screen == Screen::joins ? available.joins : available.operations);
		out += std::string("<a href=\"") + link.href + "\"" + (link.screen == current ? " aria-current=\"page\"" : "") + (open ? "" : " hidden") + ">" + link.label + "</a>";
	}
	return out + "</nav></div></div>";
}

} // namespace concordia::web
