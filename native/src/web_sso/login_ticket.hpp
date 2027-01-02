// Domain: web-access
// @spec Cernere への自動接続 / ログインの行き来
// ログインを始めたブラウザだけが終えられるようにする控え (state と PKCE の元の値) と、戻り先の決まり。
// 控えは暗号化した Cookie でブラウザに持たせ、サーバには何も残さない。入出力は文字列だけ。
#pragma once
#include "shared/secret_box.hpp"
#include "web_sso/policy.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::web_sso {

inline constexpr std::string_view kLoginPath = "/auth/cernere/login";
inline constexpr std::string_view kCallbackPath = "/auth/cernere/callback";
inline constexpr std::string_view kTicketCookie = "__Host-cc-login";
//入った直後の印。入った直後にまたログインへ戻されたら、自動で回り続けずに止める
inline constexpr std::string_view kEnteredCookie = "__Host-cc-entered";
inline constexpr std::int64_t kTicketSeconds = 600;
inline constexpr std::int64_t kEnteredSeconds = 15;

struct LoginTicket {
	std::string state;
	std::string verifier;	//PKCE の元の値。Cernere へは、サーバどうしの通信でだけ渡す
	std::string to;	//ログインの後に開く Cc の画面
	std::int64_t expires_at = 0;	//秒
};

//新しい控え。to が Cc の画面でなければ "/" にする
LoginTicket new_ticket(std::string_view to, std::int64_t now);
std::string code_challenge(const LoginTicket& ticket);

std::string ticket_cookie(const LoginTicket& ticket, const shared::SecretBox& box);
//開けない・期限切れ・state が違うなら nullopt
std::optional<LoginTicket> read_ticket(const std::optional<std::string>& cookie_header, std::string_view state, const shared::SecretBox& box, std::int64_t now);
std::string clear_ticket_cookie();
std::string entered_cookie();

//Cc の中の場所か ("/control?x=1")。ほかのサイトへ移る書き方とログイン自身は受けない
bool is_local_place(std::string_view to);
//人がページを開いた要求か (画面の中の取得や、ほかのサイトの枠ではなく)。ログインへ回してよいのはこれだけ
bool is_page_visit(std::string_view method, const HeaderReader& header);
//ログインを始める場所。to は今の要求の target
std::string login_location(std::string_view to);

} // namespace concordia::web_sso
