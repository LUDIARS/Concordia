#include "unity_hub/server.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/zlib/inflate_stream.hpp>
#include <boost/crc.hpp>

#include <array>
#include <deque>
#include <set>
#include <stdexcept>
#include <thread>

namespace concordia::unity_hub {

namespace {

namespace beast = boost::beast;
namespace bhttp = boost::beast::http;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;
using tcp = net::ip::tcp;

constexpr std::size_t kMaxConnections = 256;
constexpr std::size_t kMaxQueuedFrames = 1000;	//読まない相手のために溜める上限
constexpr int kMaxRunningPerConnection = 8;
constexpr unsigned kLaneThreads = 8;
constexpr std::size_t kHeaderLimit = 16 * 1024;
constexpr std::chrono::seconds kHeaderTimeout{10};
constexpr std::chrono::minutes kBodyTimeout{5};
constexpr std::chrono::seconds kStopGrace{1};
constexpr const char* kTooLarge = "payload too large";

using Request = bhttp::request<bhttp::string_body>;

std::optional<std::string> header(const Request& request, std::string_view name) {
	const auto it = request.find(name);
	return it == request.end() ? std::nullopt : std::optional(std::string(it->value()));
}

bool wants_upgrade(const Request& request) {
	return request.find(bhttp::field::upgrade) != request.end() && bhttp::token_list(request[bhttp::field::connection]).exists("upgrade");
}

//WebSocket にできない理由 (TS 版 upgradeProblem と同じ順と文言)
std::optional<std::string> upgrade_problem(const Request& request, std::string_view path) {
	if (path != kSocketPath) return "not found";
	if (request.method() != bhttp::verb::get) return "method must be GET";
	if (!bhttp::token_list(request[bhttp::field::upgrade]).exists("websocket")) return "missing upgrade: websocket";
	if (request[bhttp::field::sec_websocket_version] != "13") return "unsupported websocket version";
	const auto key = lapilli::crypto::base64_decode(std::string(request[bhttp::field::sec_websocket_key]));
	if (!key || key->size() != 16) return "invalid sec-websocket-key";
	return std::nullopt;
}

} // namespace

std::optional<std::string> gunzip(std::string_view packed, std::size_t limit) {
	constexpr std::size_t kFixedHeader = 10;
	constexpr std::size_t kTrailer = 8;
	const auto byte = [&](std::size_t at) { return static_cast<unsigned char>(packed[at]); };
	if (packed.size() < kFixedHeader + kTrailer || byte(0) != 0x1f || byte(1) != 0x8b || byte(2) != 8) return std::nullopt;
	const auto flags = byte(3);
	auto at = kFixedHeader;
	const auto end = packed.size() - kTrailer;
	const auto skip_text = [&] {
		while (at < end && packed[at] != '\0') ++at;
		++at;
	};
	if ((flags & 0x04) != 0 && at + 2 <= end) at += 2U + byte(at) + (std::size_t{byte(at + 1)} << 8);	//FEXTRA
	if ((flags & 0x08) != 0) skip_text();	//FNAME
	if ((flags & 0x10) != 0) skip_text();	//FCOMMENT
	if ((flags & 0x02) != 0) at += 2;	//FHCRC
	if (at >= end) return std::nullopt;

	beast::zlib::inflate_stream stream;
	beast::zlib::z_params params{};
	params.next_in = packed.data() + at;
	params.avail_in = end - at;
	std::string out;
	std::array<char, 32 * 1024> piece{};
	beast::error_code ec;
	while (!ec) {
		params.next_out = piece.data();
		params.avail_out = piece.size();
		stream.write(params, beast::zlib::Flush::sync, ec);
		const auto wrote = piece.size() - params.avail_out;
		if (out.size() + wrote > limit) throw HubError(ErrorCode::invalid_request, kTooLarge);
		out.append(piece.data(), wrote);
		if (!ec && wrote == 0) return std::nullopt;	//途中で終わっている
	}
	if (ec != beast::zlib::error::end_of_stream || params.avail_in != 0) return std::nullopt;
	const auto word = [&](std::size_t from) {
		return std::uint32_t{byte(from)} | (std::uint32_t{byte(from + 1)} << 8) | (std::uint32_t{byte(from + 2)} << 16) | (std::uint32_t{byte(from + 3)} << 24);
	};
	boost::crc_32_type crc;
	crc.process_bytes(out.data(), out.size());
	if (crc.checksum() != word(end) || static_cast<std::uint32_t>(out.size()) != word(end + 4)) return std::nullopt;
	return out;
}

namespace {
struct Connection;
}

struct HubServer::Impl {
	ServerOptions options;
	ServerDeps deps;
	net::io_context ioc{1};
	tcp::acceptor acceptor{ioc};
	net::steady_timer stop_timer{ioc};
	net::thread_pool lanes{kLaneThreads};
	std::optional<net::executor_work_guard<net::io_context::executor_type>> guard;
	std::thread thread;
	bool stopping = false;	//ここから下は送受信の糸だけが触る
	std::set<std::shared_ptr<Connection>> connections;

	Impl(ServerOptions o, ServerDeps d) : options(std::move(o)), deps(std::move(d)) {}
	void accept();
	//仕事の糸で動かす。例外は記録だけして止めない
	template <class Work>
	void run(Work work) {
		net::post(lanes, [this, work = std::move(work)]() mutable {
			try {
				work();
			} catch (const std::exception& error) {
				deps.warn(std::string("hub request failed: ") + error.what());
			}
		});
	}
};

namespace {

//1 本の TCP 接続。HTTP の要求 1 つか、WebSocket 1 本
struct Connection : std::enable_shared_from_this<Connection> {
	struct Out {
		std::string text;
		std::optional<websocket::close_reason> close;
	};

	HubServer::Impl& hub;
	websocket::stream<beast::tcp_stream> ws;
	beast::flat_buffer buffer;
	std::optional<bhttp::request_parser<bhttp::string_body>> parser;
	Request request;
	bhttp::response<bhttp::string_body> response;
	net::steady_timer auth_timer;
	Origin origin;
	std::shared_ptr<Session> session;	//WebSocket になってから
	std::deque<Out> queue;
	bool writing = false;
	bool closing = false;	//閉じる知らせを積んだ
	bool reading = false;
	int running = 0;

	Connection(HubServer::Impl& owner, tcp::socket socket) : hub(owner), ws(std::move(socket)), auth_timer(owner.ioc) {}
	beast::tcp_stream& stream() { return beast::get_lowest_layer(ws); }

	void start() {
		parser.emplace();
		parser->header_limit(kHeaderLimit);
		parser->body_limit(kMaxReportBytes);
		stream().expires_after(kHeaderTimeout);
		bhttp::async_read_header(stream(), buffer, *parser, [self = shared_from_this()](beast::error_code ec, std::size_t) { self->on_header(ec); });
	}

	void on_header(beast::error_code ec) {
		if (ec == bhttp::error::body_limit) return refuse(413, kTooLarge);
		if (ec) return finish();
		if (wants_upgrade(parser->get())) {
			request = parser->release();
			return upgrade();
		}
		stream().expires_after(kBodyTimeout);
		bhttp::async_read(stream(), buffer, *parser, [self = shared_from_this()](beast::error_code error, std::size_t) {
			if (error == bhttp::error::body_limit) return self->refuse(413, kTooLarge);
			if (error) return self->finish();
			self->request = self->parser->release();
			self->on_request();
		});
	}

	std::string_view path() const {
		const auto target = std::string_view(request.target().data(), request.target().size());
		return target.substr(0, target.find('?'));
	}

	void read_origin() {
		beast::error_code ec;
		const auto endpoint = stream().socket().remote_endpoint(ec);
		origin = {header(request, "cf-ipcountry"), header(request, "cf-connecting-ip"), ec ? std::nullopt : std::optional(endpoint.address().to_string())};
	}

	//---- HTTP

	void on_request() {
		const auto at = path();
		if (at == "/health") return request.method() == bhttp::verb::get ? answer({200, hub.deps.health()}) : refuse(405, "method not allowed");
		if (at != kReportPath) return answer(http_error(ErrorCode::not_found, "not found"));
		if (request.method() != bhttp::verb::post) return refuse(405, "method not allowed");
		read_origin();
		hub.run([self = shared_from_this()] {
			auto reply = self->report();
			net::post(self->hub.ioc, [self, reply = std::move(reply)] { self->answer(reply); });
		});
	}

	HttpAnswer report() {
		try {
			auto body = std::move(request.body());
			if (lapilli::text::ascii_iequals(lapilli::text::js_trim(header(request, "content-encoding").value_or("")), "gzip")) {
				auto plain = gunzip(body, kMaxReportBytes);
				if (!plain) return http_error(ErrorCode::invalid_request, "body is not gzip");
				body = std::move(*plain);
			}
			return hub.deps.report(origin, header(request, "authorization"), body);
		} catch (const HubError& error) {
			auto reply = http_error(error.code, error.what());
			if (std::string_view(error.what()) == kTooLarge) reply.status = 413;
			return reply;
		} catch (const std::exception& error) {
			hub.deps.warn(std::string("hub report failed: ") + error.what());
			return http_error(ErrorCode::internal, "internal error");
		}
	}

	void refuse(int status, const char* message) {
		auto reply = http_error(ErrorCode::invalid_request, message);
		reply.status = status;
		answer(reply);
	}

	void answer(const HttpAnswer& reply) { write(reply.status, "application/json; charset=utf-8", lapilli::json::stringify(reply.body)); }

	void write(int status, const char* type, std::string body) {
		response = bhttp::response<bhttp::string_body>(static_cast<bhttp::status>(status), 11);
		response.set(bhttp::field::content_type, type);
		response.keep_alive(false);
		response.body() = std::move(body);
		response.prepare_payload();
		stream().expires_after(kHeaderTimeout);
		bhttp::async_write(stream(), response, [self = shared_from_this()](beast::error_code, std::size_t) {
			beast::error_code ignored;
			self->stream().socket().shutdown(tcp::socket::shutdown_both, ignored);
			self->finish();
		});
	}

	//---- WebSocket

	void upgrade() {
		if (const auto problem = upgrade_problem(request, path())) return write(*problem == "not found" ? 404 : 400, "text/plain", *problem);
		read_origin();
		stream().expires_never();
		websocket::stream_base::timeout timeout{};
		timeout.handshake_timeout = kHeaderTimeout;
		timeout.idle_timeout = hub.options.idle_timeout;
		timeout.keep_alive_pings = true;
		ws.set_option(timeout);
		ws.read_message_max(kMaxFrameBytes);
		ws.async_accept(request, [self = shared_from_this()](beast::error_code ec) { self->on_open(ec); });
	}

	void on_open(beast::error_code ec) {
		if (ec || hub.stopping) return finish();
		//Session は Registry が持ち続けるので、こちらは弱く持たせる
		const std::weak_ptr<Connection> weak = shared_from_this();
		auto& ioc = hub.ioc;
		const auto post = [weak, &ioc](Out out) {
			net::post(ioc, [weak, out = std::move(out)]() mutable {
				if (const auto self = weak.lock()) self->enqueue(std::move(out));
			});
		};
		session = hub.deps.open({[post](std::string text) { post({std::move(text), std::nullopt}); },
									[post](int code, const std::string& reason) {
										websocket::close_reason why(static_cast<websocket::close_code>(code));
										why.reason = reason.substr(0, 120);
										post({{}, why});
									}},
			origin, header(request, "authorization"));
		on_lane([](Session& s) { s.start(); }, [](Connection& self) {
			self.wait_for_auth();
			self.read();
		});
	}

	//work を仕事の糸で、then を送受信の糸に戻って動かす
	template <class Work, class Then>
	void on_lane(Work work, Then then) {
		hub.run([self = shared_from_this(), work, then] {
			try {
				work(*self->session);
			} catch (const std::exception& error) {
				self->hub.deps.warn(std::string("hub message failed: ") + error.what());
			}
			net::post(self->hub.ioc, [self, then] { then(*self); });
		});
	}

	void wait_for_auth() {
		if (closing || session->is_open()) return;
		auth_timer.expires_after(hub.options.auth_timeout);
		auth_timer.async_wait([self = shared_from_this()](beast::error_code ec) {
			if (!ec) self->on_lane([](Session& s) { s.auth_timed_out(); }, [](Connection&) {});
		});
	}

	void read() {
		if (reading || running >= kMaxRunningPerConnection) return;
		reading = true;
		ws.async_read(buffer, [self = shared_from_this()](beast::error_code ec, std::size_t) { self->on_frame(ec); });
	}

	void on_frame(beast::error_code ec) {
		reading = false;
		if (ec) return finish();
		const auto work = [text = beast::buffers_to_string(buffer.data()), binary = ws.got_binary()](Session& s) { s.receive(text, binary); };
		buffer.consume(buffer.size());
		const bool together = session->is_open();
		++running;
		on_lane(work, [](Connection& self) {
			--self.running;
			if (self.session->is_open()) self.auth_timer.cancel();
			self.read();
		});
		if (together) read();
	}

	void enqueue(Out out) {
		if (closing) return;
		if (queue.size() >= kMaxQueuedFrames) return stream().cancel();
		closing = out.close.has_value();
		queue.push_back(std::move(out));
		if (!writing) write_next();
	}

	void write_next() {
		writing = !queue.empty();
		if (!writing) return;
		if (queue.front().close) {
			ws.async_close(*queue.front().close, [self = shared_from_this()](beast::error_code) { self->queue.clear(); });
			return;
		}
		ws.text(true);
		ws.async_write(net::buffer(queue.front().text), [self = shared_from_this()](beast::error_code ec, std::size_t) {
			if (ec) return self->queue.clear();
			self->queue.pop_front();
			self->write_next();
		});
	}

	void shutdown() {
		auth_timer.cancel();
		if (!session) return stream().cancel();
		enqueue({{}, websocket::close_reason(websocket::close_code::going_away, "server shutting down")});
	}

	//読み終わった (相手が切った・閉じ終えた・誤り)。何度呼んでもよい
	void finish() {
		closing = true;
		auth_timer.cancel();
		if (session) session->closed();
		hub.connections.erase(shared_from_this());
		if (hub.stopping && hub.connections.empty()) hub.stop_timer.cancel();
	}
};

} // namespace

void HubServer::Impl::accept() {
	acceptor.async_accept(ioc, [this](beast::error_code ec, tcp::socket socket) {
		if (!ec && connections.size() < kMaxConnections) {
			const auto connection = std::make_shared<Connection>(*this, std::move(socket));
			connections.insert(connection);
			connection->start();
		}
		if (acceptor.is_open()) accept();
	});
}

HubServer::HubServer(ServerOptions options, ServerDeps deps) : impl_(std::make_unique<Impl>(std::move(options), std::move(deps))) {}

HubServer::~HubServer() { stop(); }

std::uint16_t HubServer::start() {
	auto& hub = *impl_;
	try {
		const tcp::endpoint endpoint(net::ip::make_address(hub.options.host), hub.options.port);
		hub.acceptor.open(endpoint.protocol());
		hub.acceptor.set_option(net::socket_base::reuse_address(true));
		hub.acceptor.bind(endpoint);
		hub.acceptor.listen(net::socket_base::max_listen_connections);
	} catch (const std::exception& error) {
		throw std::runtime_error(std::string("glab unity hub listener: ") + error.what());
	}
	const auto port = hub.acceptor.local_endpoint().port();
	hub.guard.emplace(net::make_work_guard(hub.ioc));
	hub.accept();
	hub.thread = std::thread([&hub] { hub.ioc.run(); });
	return port;
}

void HubServer::stop() {
	auto& hub = *impl_;
	if (!hub.thread.joinable()) return;
	net::post(hub.ioc, [&hub] {
		hub.stopping = true;
		beast::error_code ignored;
		hub.acceptor.close(ignored);
		const auto open = hub.connections;
		for (const auto& connection : open) connection->shutdown();
		//閉じる挨拶を待つのは少しだけ
		hub.stop_timer.expires_after(open.empty() ? std::chrono::seconds(0) : kStopGrace);
		hub.stop_timer.async_wait([&hub](beast::error_code) { hub.ioc.stop(); });
	});
	hub.thread.join();
	hub.lanes.stop();
	hub.lanes.join();
	hub.connections.clear();
}

} // namespace concordia::unity_hub
