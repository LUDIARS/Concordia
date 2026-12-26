// Domain: team-discussion-conversation
#include "discussion/link_reader.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/text.hpp>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/network_v6.hpp>
#include <boost/asio/ip/tcp.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

namespace concordia::discussion {

using lapilli::text::ascii_lower;
using lapilli::url::Url;
using std::chrono::milliseconds;
using Clock = std::chrono::steady_clock;

namespace {

constexpr int kMaxRedirects = 3;
constexpr const char* kNeedsAccess = "認証または共有権限が必要です";
constexpr const char* kTooLarge = "資料のサイズ上限を超えました";
constexpr const char* kPublicOnly = "公開アドレスへの接続に限定されています";

struct TimedOut {};

bool in_v4(std::uint32_t address, const char* network, int bits) {
	const auto base = boost::asio::ip::make_address_v4(network).to_uint();
	const std::uint32_t mask = 0xFFFFFFFFu << (32 - bits);
	return (address & mask) == (base & mask);
}
bool in_v6(const boost::asio::ip::address_v6& address, const char* network, unsigned short bits) {
	return boost::asio::ip::make_network_v6(address, bits).canonical().address() == boost::asio::ip::make_address_v6(network);
}

bool is_ip(const std::string& host) {
	boost::system::error_code error;
	boost::asio::ip::make_address(host, error);
	return !error;
}

std::string without_last_dot(std::string host) {
	if (host.ends_with('.')) host.pop_back();
	return host;
}

void check_url(const Url& url) {
	if ((url.protocol != "https:" && url.protocol != "http:") || !url.port.empty() || !url.username.empty() || !url.password.empty() || lapilli::text::js_length(url.href()) > 2048) {
		throw LinkUnavailable("取得に対応していない URL です");
	}
	const auto host = ascii_lower(without_last_dot(url.bare_hostname()));
	if (host == "localhost" || host.ends_with(".localhost") || host.ends_with(".local") || (host.find('.') == std::string::npos && !is_ip(host))) throw LinkUnavailable(kPublicOnly);
}

bool is_sign_in(const Url& url) {
	const auto host = ascii_lower(without_last_dot(url.hostname));
	if (host == "login.microsoftonline.com" || host == "login.live.com" || host == "accounts.google.com") return true;
	const auto parts = lapilli::text::split(ascii_lower(url.pathname), '/');
	return std::any_of(parts.begin() + 1, parts.end(), [](const std::string& part) { return part == "login" || part == "log-in" || part == "signin" || part == "sign-in"; });
}

bool is_redirect(int status) { return status == 301 || status == 302 || status == 303 || status == 307 || status == 308; }

//本文を読んでよい頭か。よければ上限の大きさ
std::size_t payload_limit(const LinkResponse& head, const LinkPorts& ports) {
	const auto header = [&](const char* name) { return lapilli::http::header_value(head.headers, name).value_or(""); };
	if (head.status == 401 || head.status == 403 || !header("www-authenticate").empty()) throw LinkUnavailable(kNeedsAccess);
	if (head.status != 200) throw LinkUnavailable("リンク先を取得できませんでした（HTTP " + std::to_string(head.status) + "）");
	const auto type = document_type(lapilli::http::header_value(head.headers, "content-type"));
	const auto encoding = ascii_lower(header("content-encoding"));
	if (!type || (!encoding.empty() && encoding != "identity")) throw LinkUnavailable("対応していない文書形式または転送方式です");
	const auto limit = *type == DocumentType::html ? std::min(ports.max_bytes, ports.max_html) : ports.max_bytes;
	const auto length = lapilli::text::js_trim(header("content-length"));
	double declared = 0;
	const auto [end, error] = std::from_chars(length.data(), length.data() + length.size(), declared);
	if (error == std::errc() && end == length.data() + length.size() && declared > static_cast<double>(limit)) throw LinkUnavailable(kTooLarge);
	return limit;
}

//getaddrinfo は途中で止められないので、別の糸で引いて時間が来たら待つのをやめる
std::optional<std::vector<std::string>> system_resolve(const std::string& host, milliseconds left) {
	struct Pending {
		std::mutex mutex;
		std::condition_variable done;
		bool finished = false;
		std::vector<std::string> addresses;
	};
	const auto pending = std::make_shared<Pending>();
	std::thread([pending, name = without_last_dot(host) + "."] {
		std::vector<std::string> found;
		try {
			boost::asio::io_context io;
			boost::system::error_code error;
			for (const auto& entry : boost::asio::ip::tcp::resolver(io).resolve(name, "443", error)) found.push_back(entry.endpoint().address().to_string());
		} catch (const std::exception&) {
			found.clear();
		}
		const std::lock_guard lock(pending->mutex);
		pending->addresses = std::move(found);
		pending->finished = true;
		pending->done.notify_all();
	}).detach();
	std::unique_lock lock(pending->mutex);
	if (!pending->done.wait_for(lock, left, [&] { return pending->finished; })) return std::nullopt;
	return std::move(pending->addresses);
}

LinkResponse network_request(const Url& url, const std::string& address, milliseconds left, const BodyLimit& limit, const std::atomic<bool>* cancel) {
	lapilli::http::ClientRequest request;
	request.url = url.href();
	request.headers = {{"accept-encoding", "identity"}};
	request.address_policy = lapilli::http::AddressPolicy::public_only;
	request.pinned_addresses = std::vector<std::string>{address};
	request.connect_timeout = left;
	request.timeout = left;
	request.max_body = lapilli::unlimited;	//上限は下で数える
	request.user_agent = "Concordia";
	request.cancel = cancel;
	LinkResponse out;
	std::size_t allowed = 0;
	request.on_head = [&](const lapilli::http::ClientResponse& head) {
		out.status = head.status;
		out.headers = head.headers;
		allowed = limit(out);
	};
	request.on_chunk = [&](std::string_view chunk) {
		if (allowed == 0) return false;
		if (out.body.size() + chunk.size() > allowed) {
			out.oversized = true;
			return false;
		}
		out.body += chunk;
		return true;
	};
	try {
		lapilli::http::fetch(request);
	} catch (const lapilli::http::FetchError& error) {
		if (error.kind() == lapilli::http::FetchErrorKind::timeout) throw TimedOut{};
		throw;
	}
	return out;
}

PageRead read_document(const std::string& target, const LinkPorts& ports) {
	const auto deadline = Clock::now() + ports.timeout;
	const auto left = [&] {
		const auto out = std::chrono::duration_cast<milliseconds>(deadline - Clock::now());
		if (out.count() <= 0) throw TimedOut{};
		return out;
	};
	auto url = lapilli::url::parse(target);
	if (!url) throw std::runtime_error("invalid URL");
	for (int redirect = 0; redirect <= kMaxRedirects; ++redirect) {
		check_url(*url);
		if (ports.accept) ports.accept(*url);
		const auto host = url->bare_hostname();
		std::vector<std::string> addresses{host};
		if (!is_ip(host)) {
			auto found = ports.resolve(host, left());
			if (!found) throw TimedOut{};
			addresses = std::move(*found);
		}
		if (addresses.empty() || !std::all_of(addresses.begin(), addresses.end(), is_public_address)) throw LinkUnavailable(kPublicOnly);
		if (is_sign_in(*url)) throw LinkUnavailable(kNeedsAccess);
		const auto response = ports.request(*url, addresses.front(), left(), [&](const LinkResponse& head) { return is_redirect(head.status) ? 0 : payload_limit(head, ports); });
		if (is_redirect(response.status)) {
			const auto location = lapilli::http::header_value(response.headers, "location").value_or("");
			if (location.empty() || redirect == kMaxRedirects) throw LinkUnavailable("リダイレクト先を確認できません");
			url = url->resolve(location);
			if (!url) throw std::runtime_error("invalid redirect");
			continue;
		}
		if (response.oversized) throw LinkUnavailable(kTooLarge);
		const auto type = document_type(lapilli::http::header_value(response.headers, "content-type"));
		auto text = lapilli::text::js_trim(extract_text(type.value(), response.body, *url, left(), ports.cancel));
		left();
		if (text.empty()) throw LinkUnavailable("本文を抽出できませんでした");
		if (lapilli::text::js_length(text) > static_cast<std::size_t>(ports.max_text)) text = lapilli::text::js_slice(text, 0, ports.max_text) + "\n（以降は省略）";
		return {true, *type == DocumentType::html ? html_title(response.body) : std::string(), std::move(text)};
	}
	throw LinkUnavailable("リダイレクト回数の上限を超えました");
}

} // namespace

bool is_public_address(const std::string& address) {
	boost::system::error_code error;
	const auto parsed = boost::asio::ip::make_address(address, error);
	if (error || address.find('%') != std::string::npos) return false;
	if (parsed.is_v4()) {
		//168.63.129.16 は Azure の基盤の番地
		static constexpr std::array<std::pair<const char*, int>, 15> kBlocked = {{{"0.0.0.0", 8}, {"10.0.0.0", 8}, {"100.64.0.0", 10}, {"127.0.0.0", 8}, {"169.254.0.0", 16},
			{"172.16.0.0", 12}, {"192.0.0.0", 24}, {"192.0.2.0", 24}, {"192.88.99.0", 24}, {"192.168.0.0", 16}, {"198.18.0.0", 15}, {"198.51.100.0", 24}, {"203.0.113.0", 24},
			{"224.0.0.0", 3}, {"168.63.129.16", 32}}};
		const auto value = parsed.to_v4().to_uint();
		return std::none_of(kBlocked.begin(), kBlocked.end(), [&](const auto& range) { return in_v4(value, range.first, range.second); });
	}
	const auto v6 = parsed.to_v6();
	return in_v6(v6, "2000::", 3) && !in_v6(v6, "2001::", 23) && !in_v6(v6, "2001:db8::", 32) && !in_v6(v6, "2002::", 16) && !in_v6(v6, "3fff::", 20);
}

LinkPorts network_link_ports(const std::atomic<bool>* cancel) {
	LinkPorts out;
	out.resolve = system_resolve;
	out.request = [cancel](const Url& url, const std::string& address, milliseconds left, const BodyLimit& limit) { return network_request(url, address, left, limit, cancel); };
	out.cancel = cancel;
	return out;
}

PageRead read_page(const std::string& target, const LinkPorts& ports) {
	const auto started = Clock::now();
	try {
		return read_document(target, ports);
	} catch (const LinkUnavailable& error) {
		if (Clock::now() - started < ports.timeout) return {false, {}, error.what()};
	} catch (const TimedOut&) {
		return {false, {}, "取得時間の上限を超えました"};
	} catch (const std::exception&) {
		//理由の文は宛先などを含みうるので出さない
		if (Clock::now() - started < ports.timeout) return {false, {}, "リンク先の取得または本文抽出に失敗しました"};
	}
	return {false, {}, "取得時間の上限を超えました"};
}

LinkRead read_link(const std::string& target, const LinkPorts& ports) {
	auto page = read_page(target, ports);
	return {page.read, std::move(page.text)};
}

} // namespace concordia::discussion
