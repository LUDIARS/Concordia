// Domain: web-access
#include "web_sso/login_ticket.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/json.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>

namespace concordia::web_sso {

using lapilli::Json;

namespace {

constexpr std::size_t kMaxPlace = 1500;	//Cookie は 4 KB まで
constexpr std::string_view kTicketKind = "cc-login";

std::string secret() { return lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(32)); }

std::string cookie(std::string_view name, std::string_view value, std::int64_t max_age) {
	return std::string(name) + "=" + std::string(value) + "; Path=/; Max-Age=" + std::to_string(max_age) + "; Secure; HttpOnly; SameSite=Lax";
}

std::string text_of(const Json& object, const char* key) {
	const auto it = object.find(key);
	return it != object.end() && it->is_string() ? it->get<std::string>() : "";
}

} // namespace

LoginTicket new_ticket(std::string_view to, std::int64_t now) { return {secret(), secret(), is_local_place(to) ? std::string(to) : "/", now + kTicketSeconds}; }

std::string code_challenge(const LoginTicket& ticket) { return lapilli::crypto::base64url_encode(lapilli::crypto::sha256_raw(ticket.verifier)); }

std::string ticket_cookie(const LoginTicket& ticket, const shared::SecretBox& box) {
	const Json body{{"kind", kTicketKind}, {"state", ticket.state}, {"verifier", ticket.verifier}, {"to", ticket.to}, {"expires_at", ticket.expires_at}};
	return cookie(kTicketCookie, lapilli::url::encode_uri_component(box.encrypt(lapilli::json::stringify(body))), kTicketSeconds);
}

std::optional<LoginTicket> read_ticket(const std::optional<std::string>& cookie_header, std::string_view state, const shared::SecretBox& box, std::int64_t now) {
	const auto plain = box.decrypt(read_cookie(kTicketCookie, cookie_header));
	const auto body = plain ? lapilli::json::try_parse(*plain) : std::nullopt;
	if (!body || !body->is_object() || text_of(*body, "kind") != kTicketKind) return std::nullopt;
	const auto expires = body->find("expires_at");
	LoginTicket ticket{text_of(*body, "state"), text_of(*body, "verifier"), text_of(*body, "to"), expires != body->end() && expires->is_number_integer() ? expires->get<std::int64_t>() : 0};
	if (ticket.state.empty() || ticket.expires_at <= now || !is_local_place(ticket.to)) return std::nullopt;
	if (!lapilli::crypto::constant_time_equal(ticket.state, state)) return std::nullopt;
	return ticket;
}

std::string clear_ticket_cookie() { return cookie(kTicketCookie, "", 0); }
std::string entered_cookie() { return cookie(kEnteredCookie, "1", kEnteredSeconds); }

bool is_local_place(std::string_view to) {
	if (to.empty() || to.size() > kMaxPlace || to.front() != '/') return false;
	if (to.starts_with("//") || to.starts_with("/auth/cernere/")) return false;
	return std::ranges::none_of(to, [](unsigned char c) { return c <= 0x20 || c >= 0x7f || c == '\\' || c == '#'; });
}

bool is_page_visit(std::string_view method, const HeaderReader& header) {
	if (method != "GET" && method != "HEAD") return false;
	if (const auto mode = header("sec-fetch-mode")) return *mode == "navigate" && header("sec-fetch-dest").value_or("document") == "document";
	return lapilli::text::ascii_lower(header("accept").value_or("")).contains("text/html");
}

std::string login_location(std::string_view to) {
	const std::string start(kLoginPath);
	return is_local_place(to) && to != "/" ? start + "?" + lapilli::url::serialize_query({{"to", std::string(to)}}) : start;
}

} // namespace concordia::web_sso
