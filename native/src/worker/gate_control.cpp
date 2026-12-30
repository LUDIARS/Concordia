// Domain: execution-worker
// @implements SPEC-CC-WORKER-GATE-CLIENT
#include "worker/gate_control.hpp"

#include "chain/run_relay_contract.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/http/client.hpp>

#include <algorithm>
#include <chrono>
#include <utility>

namespace concordia::worker {

using lapilli::Json;
using session_runs::AttemptCall;
using session_runs::LauncherCall;
using namespace worker_gate;

namespace {

constexpr std::int64_t kActiveEvery = 5'000;	//ひと月続けても、入り口の無料の量 (100 万回) に収まる間
constexpr std::int64_t kIdleEvery = 30'000;
constexpr std::int64_t kSlowestEvery = 60'000;
constexpr std::int64_t kStaysActive = 60'000;
constexpr std::int64_t kFirstRetry = 1'000;
constexpr int kMostDoublings = 6;
constexpr std::size_t kMostPolls = 64;
constexpr std::chrono::milliseconds kOpenWithin{15'000};

ControlAnswer failed(int status, const char* error) { return {status, lapilli::json::stringify(Json{{"error", error}})}; }

//大勢が同じ時に聞かないように、前後 10% ずらす
std::int64_t jittered(std::int64_t base) {
	const auto byte = static_cast<unsigned char>(lapilli::crypto::random_bytes(1).front());
	return base * (900 + (static_cast<std::int64_t>(byte) * 200 / 255)) / 1000;
}
std::int64_t backoff(std::int64_t base, int failures) { return std::min(kSlowestEvery, base << std::min(failures, kMostDoublings)); }

std::string text(const Json& object, const char* name) {
	const auto it = object.find(name);
	return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}
std::int64_t whole(const Json& object, const char* name) {
	const auto it = object.find(name);
	return it != object.end() && it->is_number_integer() ? it->get<std::int64_t>() : 0;
}
bool has_work(const std::string& reserved) {
	const auto body = lapilli::json::try_parse(reserved);
	return body && body->is_object() && body->contains("reserved") && body->at("reserved").is_array() && !body->at("reserved").empty();
}

} // namespace

GateControl::GateControl(Identity identity, Options options) : identity_(std::move(identity)), options_(std::move(options)) {
	if (options_.use_socket) keeper_ = std::jthread([this](const std::stop_token& stop) { keep_open(stop); });
}

GateControl::~GateControl() {
	stopping_ = true;
	keeper_.request_stop();
	if (keeper_.joinable()) keeper_.join();
	lose_all();
}

void GateControl::say(const std::string& line) {
	{
		const std::lock_guard lock(mutex_);
		if (last_said_ == line) return;
		last_said_ = line;
	}
	if (options_.log) options_.log(line);
}

std::string GateControl::framed(const std::string& call, const Json& params, const std::string& known, const std::string& id) const {
	Json ask{{"v", 1}, {"id", id}, {"call", call}, {"params", params}};
	if (!known.empty()) ask["known"] = known;
	{
		const std::lock_guard lock(mutex_);
		ask["epoch"] = epoch_;
		ask["at"] = options_.now_ms() + offset_ms_;
	}
	return seal(identity_.key, Direction::Ask, identity_.node, lapilli::json::stringify(ask));
}

std::optional<GateControl::Said> GateControl::read_answer(std::string_view raw, std::string_view id) {
	const auto frame = parse_frame(raw);
	if (!frame || frame->sender != kControlName || frame->public_key != identity_.control_key || !opens(*frame, Direction::Answer)) return std::nullopt;
	const auto body = lapilli::json::try_parse(frame->payload);
	if (!body || !body->is_object() || text(*body, "node") != identity_.node || text(*body, "id") != id) return std::nullopt;
	const auto now = options_.now_ms();
	{
		const std::lock_guard lock(mutex_);
		epoch_ = text(*body, "epoch");
		offset_ms_ = whole(*body, "now") - now;
		answered_at_ = now;
	}
	if (const auto wait = whole(*body, "retryAfterMs"); wait > 0) hold(wait);
	auto refused = text(*body, "refused");
	if (!refused.empty()) return Said{.kind = Said::Kind::Refused, .status = 0, .body = {}, .refused = std::move(refused)};
	return Said{.kind = Said::Kind::Answered, .status = static_cast<int>(whole(*body, "status")), .body = text(*body, "body"), .refused = {}};
}

void GateControl::hold(std::int64_t for_ms) {
	const std::lock_guard lock(mutex_);
	held_until_ = std::max(held_until_, options_.now_ms() + std::clamp<std::int64_t>(for_ms, 0, kSlowestEvery));
}

GateControl::Said GateControl::post(const std::string& id, const std::string& frame) {
	lapilli::http::ClientRequest request;
	request.method = "POST";
	request.url = identity_.control.base + kCallPath;
	request.headers.emplace_back("content-type", "text/plain; charset=utf-8");
	request.body = frame;
	request.timeout = chain::kRunRelayWait;
	request.max_body = kMaxFrame;
	request.user_agent = "concordia-worker";
	request.cancel = &stopping_;
	lapilli::http::FetchFailure failure;
	const auto response = lapilli::http::try_fetch(request, &failure);
	using Kind = lapilli::http::FetchErrorKind;
	if (!response) {
		//つながる前に終わったと分かる物だけ。ほかは、届いたかもしれない
		const bool never = failure.kind == Kind::dns || failure.kind == Kind::connect || failure.kind == Kind::tls;
		return {.kind = never ? Said::Kind::NotSent : Said::Kind::NoAnswer, .status = 0, .body = {}, .refused = {}};
	}
	if (auto said = read_answer(response->body, id)) return std::move(*said);
	//間の入り口が答えた。待てと言われたら待つ
	if (const auto after = response->header("retry-after")) {
		const bool number = !after->empty() && after->size() <= 6 && after->find_first_not_of("0123456789") == std::string::npos;
		hold(number ? std::stoll(*after) * 1000 : kFirstRetry);
	}
	say("the answer is not signed by the control (HTTP " + std::to_string(response->status) + ")");
	return {.kind = Said::Kind::NoAnswer, .status = response->status, .body = {}, .refused = {}};
}

std::optional<GateControl::Said> GateControl::over_socket(const std::string& id, const std::string& frame) {
	std::shared_ptr<GateSocket> socket;
	std::future<std::string> answer;
	{
		const std::lock_guard lock(mutex_);
		if (!socket_ || !socket_->is_open()) return std::nullopt;
		socket = socket_;
		answer = waiting_[id].get_future();
	}
	const auto forget = [&] {
		const std::lock_guard lock(mutex_);
		waiting_.erase(id);
	};
	if (!socket->send(frame)) {
		forget();
		return std::nullopt;
	}
	const Said lost{.kind = Said::Kind::NoAnswer, .status = 0, .body = {}, .refused = {}};
	if (answer.wait_for(chain::kRunRelayWait) != std::future_status::ready) {
		forget();
		return lost;
	}
	return read_answer(answer.get(), id).value_or(lost);	//切れたときは空の文字列が入る
}

GateControl::Said GateControl::ask_once(const std::string& call, const Json& params, const std::string& known, bool may_use_socket) {
	{
		const std::lock_guard lock(mutex_);
		if (options_.now_ms() < held_until_) return {.kind = Said::Kind::Refused, .status = 0, .body = {}, .refused = "busy"};
	}
	const auto id = lapilli::crypto::random_hex(16);
	const auto frame = framed(call, params, known, id);
	if (frame.size() > kMaxFrame) return {.kind = Said::Kind::Refused, .status = 0, .body = {}, .refused = "bad_request"};
	if (may_use_socket) {
		if (auto said = over_socket(id, frame)) return std::move(*said);
	}
	return post(id, frame);
}

GateControl::Said GateControl::meet() {
	auto met = ask_once("hello", Json::object(), {}, false);
	if (met.kind == Said::Kind::Refused && (met.refused == "stale_epoch" || met.refused == "clock")) met = ask_once("hello", Json::object(), {}, false);
	return met;
}

std::string GateControl::probe() {
	const auto met = meet();
	switch (met.kind) {
	case Said::Kind::Answered: return {};
	case Said::Kind::Refused: return "管制が断った (" + met.refused + ")";
	case Said::Kind::NotSent: return "管制の入り口に届かない (名前の引き方・TLS・通信)";
	case Said::Kind::NoAnswer: break;
	}
	if (met.status == 401) return "この鍵はまだ認められていない。Cernere に、この名前・公開鍵・管制への組・権限が登録されているかを見る";
	if (met.status == 503) return "管制がまだ Cernere の一覧を受け取っていないか、入り口が混んでいる";
	return "管制の署名の無い答え (HTTP " + std::to_string(met.status) + ")。間の入り口の設定か、つなぎ先の案内が古い";
}

GateControl::Said GateControl::ask(const std::string& call, const Json& params, const std::string& known) {
	auto said = ask_once(call, params, known, true);
	if (said.kind == Said::Kind::Refused && (said.refused == "stale_epoch" || said.refused == "clock")) said = ask_once(call, params, known, true);
	return said;
}

ControlAnswer GateControl::told(const Said& said) {
	switch (said.kind) {
	case Said::Kind::NotSent: return failed(503, "control_unreachable");
	case Said::Kind::NoAnswer: return failed(504, "control_no_answer");
	case Said::Kind::Answered: return {said.status, said.body};
	case Said::Kind::Refused: break;
	}
	if (said.refused == "bad_request") return failed(400, "invalid_body");
	if (said.refused == "replayed") return failed(504, "control_no_answer");	//前の 1 通が届いている
	if (said.refused == "busy" || said.refused == "stale_epoch") return failed(503, "control_unavailable");
	say("the control refuses this worker: " + said.refused);
	return failed(503, "control_refused");
}

ControlAnswer GateControl::reserved(const Json& params) {
	//拠点とトークンの両方が同じ相手にだけ、前の答えを返す
	const auto name = lapilli::crypto::sha256_hex(lapilli::json::stringify(Json::array({params.at("site"), params.at("token")})));
	std::string known;
	{
		const std::lock_guard lock(mutex_);
		if (polls_.size() >= kMostPolls && !polls_.contains(name)) polls_.clear();
		const auto& poll = polls_[name];
		const bool live = socket_ && socket_->is_open();
		if (!live && options_.now_ms() < poll.next_at) return poll.good ? ControlAnswer{200, poll.body} : failed(503, "control_unreachable");
		known = poll.tag;
	}
	const auto said = ask("launcher", params, known);
	const std::lock_guard lock(mutex_);
	auto& poll = polls_[name];
	const auto now = options_.now_ms();
	const bool same = said.kind == Said::Kind::Answered && said.status == 304 && !poll.tag.empty();
	if (said.kind != Said::Kind::Answered || (said.status != 200 && !same)) {
		poll.good = false;
		poll.failures += 1;
		poll.next_at = now + jittered(backoff(kFirstRetry, poll.failures));
		if (said.kind == Said::Kind::Answered) return {said.status, said.body};
		return failed(said.kind == Said::Kind::NoAnswer ? 504 : 503, said.kind == Said::Kind::NoAnswer ? "control_no_answer" : "control_unreachable");
	}
	if (!same) {
		poll.body = said.body;
		poll.tag = lapilli::crypto::sha256_hex(said.body);
	}
	poll.good = true;
	poll.failures = 0;
	poll.next_at = now + jittered(has_work(poll.body) || now < busy_until_ ? kActiveEvery : kIdleEvery);
	return {200, poll.body};
}

ControlAnswer GateControl::launcher(LauncherCall call, const std::string& site, const std::string& token, const std::string& body) {
	const Json params{{"call", std::string(session_runs::name_of(call))}, {"site", site}, {"token", token}, {"body", body}};
	if (call == LauncherCall::Reserved) return reserved(params);
	{
		const std::lock_guard lock(mutex_);
		busy_until_ = options_.now_ms() + kStaysActive;
		for (auto& [name, poll] : polls_) poll.next_at = 0;	//予約が動いたので、次は新しく聞く
	}
	return told(ask("launcher", params));
}

ControlAnswer GateControl::attempt(AttemptCall call, const std::string& proof, const std::string& body) {
	return told(ask("attempt", Json{{"call", std::string(session_runs::name_of(call))}, {"proof", proof}, {"body", body}}));
}

ControlAnswer GateControl::recover(const std::string& body) { return told(ask("attempt", Json{{"call", chain::kRunRelayRecover}, {"proof", ""}, {"body", body}})); }
ControlAnswer GateControl::put(chain::RelayCall call, const std::string& body) { return told(ask(call == chain::RelayCall::State ? "state" : "harness", Json{{"body", body}})); }

bool GateControl::connected() const {
	const std::lock_guard lock(mutex_);
	return (socket_ && socket_->is_open()) || (answered_at_ != 0 && options_.now_ms() - answered_at_ < kSlowestEvery);
}

std::string GateControl::route() const {
	const std::lock_guard lock(mutex_);
	return socket_ && socket_->is_open() ? "wss" : "https";
}

void GateControl::lose_all() {
	std::map<std::string, std::promise<std::string>, std::less<>> lost;
	{
		const std::lock_guard lock(mutex_);
		lost.swap(waiting_);
	}
	for (auto& [id, answer] : lost) answer.set_value({});
}

void GateControl::keep_open(const std::stop_token& stop) {
	int failures = 0;
	const auto rest = [&](std::int64_t for_ms) {
		std::unique_lock lock(mutex_);
		changed_.wait_for(lock, stop, std::chrono::milliseconds(for_ms), [] { return false; });
	};
	while (!stop.stop_requested()) {
		//起動の印と時計を合わせてから開く。開く要求は断られても中身が読めないため
		const auto met = meet();
		std::shared_ptr<GateSocket> socket;
		if (met.kind == Said::Kind::Answered && !stop.stop_requested()) {
			GateSocket::Events events;
			events.on_message = [this](std::string&& message) {
				//番号だけを先に見て、待っている側に渡す。署名は受け取った側が確かめる
				const auto frame = parse_frame(message);
				const auto body = frame ? lapilli::json::try_parse(frame->payload) : std::nullopt;
				if (!body || !body->is_object()) return;
				const auto id = text(*body, "id");
				std::promise<std::string> answer;
				{
					const std::lock_guard lock(mutex_);
					const auto found = waiting_.find(id);
					if (found == waiting_.end()) return;
					answer = std::move(found->second);
					waiting_.erase(found);
				}
				answer.set_value(std::move(message));
			};
			events.on_closed = [this] {
				lose_all();
				changed_.notify_all();
			};
			const auto connect = framed("connect", Json::object(), {}, lapilli::crypto::random_hex(16));
			socket = GateSocket::open(identity_.control, lapilli::crypto::base64url_encode(connect), kOpenWithin, std::move(events));
		} else if (met.kind == Said::Kind::Refused) {
			(void)told(met);
		}
		if (!socket) {
			failures += 1;
			rest(jittered(backoff(kFirstRetry, failures)));
			continue;
		}
		const auto opened_at = options_.now_ms();
		say("connected to the control over WSS");
		{
			std::unique_lock lock(mutex_);
			socket_ = socket;
			for (auto& [name, poll] : polls_) poll.next_at = 0;	//切れていた間の分を、すぐ聞き直す
			changed_.wait(lock, stop, [&] { return !socket->is_open(); });
			socket_.reset();
		}
		lose_all();
		if (stop.stop_requested()) break;
		say("the WSS line to the control was cut: using short requests until it is back");
		//すぐ切れることが続けば、間を空ける
		failures = options_.now_ms() - opened_at > kSlowestEvery ? 0 : failures + 1;
		rest(jittered(backoff(kFirstRetry, failures)));
	}
}

} // namespace concordia::worker
