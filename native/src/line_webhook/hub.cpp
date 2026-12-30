// Domain: line-webhook-relay
#include "line_webhook/hub.hpp"

#include "line_webhook/replies.hpp"
#include "line_webhook/routing.hpp"

#include <lapilli/json.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <atomic>
#include <map>
#include <sstream>
#include <thread>

namespace concordia::line_webhook {

using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

//1 つの webhook で回し先へ同時に送る数・返信・push を同時に送る数の上限
constexpr std::size_t kMaxParallel = 16;

using Clock = std::chrono::steady_clock;

ServerResponse json_response(int status, const Json& body) {
	auto response = ServerResponse::json(status, lapilli::json::stringify(body));
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

ServerResponse error_response(int status, const char* code) {
	Json body = Json::object();
	body["error"] = code;
	return json_response(status, body);
}

//ログに出してよい名前 (英小文字・数字・ハイフン)。それ以外は形だけ
std::string log_name(std::string_view value) {
	return is_name(value) ? std::string(value) : std::string("<invalid>");
}

std::int64_t elapsed_ms(Clock::time_point started) {
	return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count();
}

std::string status_text(const std::optional<int>& status) {
	return status ? std::to_string(*status) : std::string("null");
}

struct DispatchResult {
	const Delivery* delivery = nullptr;
	//2xx で応答の形が正しかった
	bool ok = false;
	//サービスの status。送れなかった・中継トークン未設定は nullopt
	std::optional<int> status;
	//失敗の理由 (ログ用。本文は含めない)
	std::string reason;
	std::vector<Reply> replies;
	bool linked = false;
	bool unlinked = false;
};

struct Payload {
	std::optional<Json> destination;
	std::vector<Json> events;
};

//署名を確かめた本文を読む。events が配列でなければ nullopt
std::optional<Payload> read_payload(std::string_view body) {
	auto value = parse_json_bytes(body);
	if (!value || !value->is_object()) return std::nullopt;
	const auto events = value->find("events");
	if (events == value->end() || !events->is_array()) return std::nullopt;
	Payload payload;
	if (const auto destination = value->find("destination"); destination != value->end()) payload.destination = *destination;
	for (const auto& event : *events) {
		if (event.is_object()) payload.events.push_back(event);
	}
	return payload;
}

std::string decoded_segment(std::string_view raw) {
	const auto decoded = lapilli::url::decode_uri_component(raw);
	return decoded ? *decoded : std::string(raw);
}

} // namespace

bool is_line_hook_path(std::string_view path) {
	if (path.rfind(kHookPathPrefix, 0) != 0) return false;
	return path.size() == kHookPathPrefix.size() || path[kHookPathPrefix.size()] == '/';
}

void run_parallel(std::size_t n, std::size_t max_threads, const std::function<void(std::size_t)>& fn) {
	if (n == 0) return;
	if (n == 1 || max_threads <= 1) {
		for (std::size_t i = 0; i < n; ++i) fn(i);
		return;
	}
	std::atomic<std::size_t> next{0};
	const auto worker = [&] {
		for (std::size_t i = next++; i < n; i = next++) fn(i);
	};
	std::vector<std::thread> threads;
	const std::size_t count = std::min(n, max_threads);
	threads.reserve(count - 1);
	for (std::size_t t = 1; t < count; ++t) threads.emplace_back(worker);
	worker();
	for (auto& thread : threads) thread.join();
}

LineHub::LineHub(HubDeps deps) : deps_(std::move(deps)) {
	if (!deps_.talk_links) throw std::invalid_argument("line webhook hub needs talk_links");
	if (!deps_.relay) deps_.relay = [](const RelayInput& input) { return relay_http(input); };
	if (!deps_.send_reply) deps_.send_reply = make_reply_sender();
	if (!deps_.send_push) deps_.send_push = make_push_sender();
	if (!deps_.ledger) deps_.ledger = std::make_shared<PushLedger>();
	if (!deps_.log) deps_.log = [](const std::string&) {};
	if (!deps_.now) {
		deps_.now = [] {
			return static_cast<std::int64_t>(
				std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
		};
	}
}

HubResult LineHub::handle(const ServerRequest& request) const {
	//push の口: /hooks/line/:channel/push/:service (POST だけ。それ以外のメソッドは受け口の 404 へ)
	if (request.method == "POST" && request.path.size() > kHookPathPrefix.size() + 1) {
		const std::string_view rest = std::string_view(request.path).substr(kHookPathPrefix.size() + 1);
		const auto first = rest.find('/');
		if (first != std::string_view::npos && first > 0) {
			const std::string_view after_channel = rest.substr(first + 1);
			if (after_channel.rfind("push/", 0) == 0) {
				const std::string_view service = after_channel.substr(5);
				if (!service.empty() && service.find('/') == std::string_view::npos) {
					return HubResult{push(request, decoded_segment(rest.substr(0, first)), decoded_segment(service)), {}};
				}
			}
		}
	}
	return webhook(request);
}

HubResult LineHub::webhook(const ServerRequest& request) const {
	const auto started = Clock::now();
	const std::string channel = request.path.size() > kHookPathPrefix.size() + 1 ? request.path.substr(kHookPathPrefix.size() + 1) : std::string();
	std::ostringstream fields;
	fields << "channel=" << log_name(channel);
	std::size_t body_bytes = 0;
	const auto respond = [&](ServerResponse response) {
		std::ostringstream line;
		line << "line webhook handled " << fields.str() << " body_bytes=" << body_bytes << " status=" << response.status
			 << " duration_ms=" << elapsed_ms(started);
		deps_.log(line.str());
		return response;
	};

	const auto services = request.method == "POST" ? channel_services(deps_.targets ? deps_.targets() : std::vector<Target>{}, channel)
													: std::vector<Target>{};
	if (services.empty()) return HubResult{respond(error_response(404, "not_found")), {}};

	if (request.body.size() > kMaxWebhookBodyBytes) return HubResult{respond(error_response(413, "payload_too_large")), {}};
	body_bytes = request.body.size();

	const ChannelSecrets secrets = deps_.secrets ? deps_.secrets(channel) : ChannelSecrets{};
	if (!secrets.channel_secret) return HubResult{respond(error_response(503, "line_channel_not_configured")), {}};
	if (!verify_signature(*secrets.channel_secret, request.body, request.header("x-line-signature"))) {
		return HubResult{respond(error_response(401, "signature_rejected")), {}};
	}

	const auto payload = read_payload(request.body);
	if (!payload) return HubResult{respond(error_response(400, "invalid_body")), {}};
	fields << " events=" << payload->events.size();

	//振り分けは純粋な判定なので、届いたトークの紐付けを先に引いておく
	std::map<std::string, std::vector<TalkLink>> links_by_talk;
	for (const auto& event : payload->events) {
		const auto talk = talk_of(event);
		if (talk && !links_by_talk.contains(talk->id)) links_by_talk[talk->id] = deps_.talk_links->for_talk(channel, talk->id);
	}
	const auto deliveries = route_events(payload->events, services, [&links_by_talk](const std::string& talk_id) {
		const auto it = links_by_talk.find(talk_id);
		return it == links_by_talk.end() ? std::vector<TalkLink>{} : it->second;
	});
	fields << " deliveries=" << deliveries.size();

	//回し先 (サービス × トーク) ごとに {destination, events} を作り直して並行に送る
	std::vector<DispatchResult> results(deliveries.size());
	run_parallel(deliveries.size(), kMaxParallel, [&](std::size_t index) {
		const Delivery& delivery = deliveries[index];
		DispatchResult& result = results[index];
		result.delivery = &delivery;
		try {
			const auto relay_token = deps_.relay_token ? deps_.relay_token(delivery.service.name) : std::nullopt;
			//中継トークンが無いとサービスは必ず 401 で落とすので送らない
			if (!relay_token || relay_token->empty()) {
				result.reason = "relay_token_not_configured";
				return;
			}
			Json body = Json::object();
			if (payload->destination) body["destination"] = *payload->destination;
			body["events"] = Json(delivery.events);
			RelayInput input;
			input.url = delivery.service.url;
			input.body = lapilli::json::stringify(body);
			input.headers = build_relay_headers(delivery.service, *relay_token, input.body.size());
			input.timeout = deps_.relay_timeout;
			const RelayOutcome outcome = deps_.relay(input);
			if (!outcome.responded) {
				result.reason = outcome.reason.empty() ? "connect" : outcome.reason;
				return;
			}
			result.status = outcome.status;
			if (outcome.status < 200 || outcome.status >= 300) {
				result.reason = "status";
				return;
			}
			auto answer = parse_service_answer(outcome.body);
			if (!answer) {
				result.reason = "invalid_answer";
				return;
			}
			result.ok = true;
			result.replies = std::move(answer->replies);
			result.linked = answer->linked;
			result.unlinked = answer->unlinked;
		} catch (...) {
			result = DispatchResult{&delivery, false, std::nullopt, "connect", {}, false, false};
		}
	});
	//応答は回し先ごとに読むので、記録は全部そろってから設定順に反映する (ふだんの相手の決まり方を一定にする)
	for (const auto& result : results) {
		if (!result.ok) continue;
		const auto& delivery = *result.delivery;
		if (delivery.link_requested && result.linked) deps_.talk_links->link(channel, delivery.talk.id, delivery.service.name, deps_.now());
		if (result.unlinked) deps_.talk_links->unlink(channel, delivery.talk.id, delivery.service.name);
	}
	//ボットが抜けたトークの紐付けは、サービスへ知らせた後に消す
	for (const auto& talk : left_talks(payload->events)) deps_.talk_links->clear_talk(channel, talk.id);

	fields << " upstream=[";
	for (std::size_t i = 0; i < results.size(); ++i) {
		fields << (i ? "," : "") << results[i].delivery->service.name << ":" << status_text(results[i].status);
		if (!results[i].reason.empty()) fields << ":" << results[i].reason;
	}
	fields << "]";
	const bool any_ok = std::any_of(results.begin(), results.end(), [](const DispatchResult& r) { return r.ok; });
	if (!results.empty() && !any_ok) return HubResult{respond(error_response(502, "upstream_failed")), {}};

	//postback を包み、replyToken ごとに設定順で合流する
	std::vector<std::vector<Reply>> groups;
	for (const auto& result : results) {
		if (!result.ok) continue;
		std::vector<Reply> group;
		for (const auto& reply : result.replies) {
			auto wrapped = wrap_reply_postbacks(reply, result.delivery->service.name);
			if (wrapped.overflow) {
				deps_.log("line postback data too long to wrap; sent unwrapped channel=" + log_name(channel) + " service=" + result.delivery->service.name);
			}
			group.push_back(std::move(wrapped.reply));
		}
		groups.push_back(std::move(group));
	}
	auto merged = merge_replies(groups);
	if (merged.dropped > 0) {
		deps_.log("line reply messages over the limit were dropped channel=" + log_name(channel) + " dropped=" + std::to_string(merged.dropped));
	}
	fields << " replies=" << merged.replies.size();
	auto response = respond(json_response(200, Json::object()));

	//返信は LINE への応答を待たせない。失敗はログだけで、LINE への 200 は変えない
	std::function<void()> after;
	if (!merged.replies.empty()) {
		after = [deps = deps_, channel, access_token = secrets.channel_access_token, replies = std::move(merged.replies)] {
			if (!access_token) {
				deps.log("line reply skipped: channel access token not configured channel=" + log_name(channel) +
					" replies=" + std::to_string(replies.size()));
				return;
			}
			std::vector<ApiOutcome> outcomes(replies.size());
			run_parallel(replies.size(), kMaxParallel, [&](std::size_t index) {
				try {
					outcomes[index] = deps.send_reply(ReplyRequest{*access_token, replies[index]});
				} catch (...) {
					outcomes[index] = ApiOutcome{false, std::nullopt};
				}
			});
			for (const auto& outcome : outcomes) {
				if (!outcome.ok) deps.log("line reply failed channel=" + log_name(channel) + " status=" + status_text(outcome.status));
			}
		};
	}
	return HubResult{std::move(response), std::move(after)};
}

ServerResponse LineHub::push(const ServerRequest& request, const std::string& channel, const std::string& service) const {
	//判定の順は 404 → 503 (トークン未発行) → 401 → 403 (push 無効) → 413 / 400
	//→ (同じ requestId なら前回の結果) → 503 (チャネルアクセストークン未設定) → 429 → 送信
	const auto started = Clock::now();
	std::ostringstream fields;
	fields << "channel=" << log_name(channel) << " service=" << log_name(service);
	const auto respond = [&](ServerResponse response) {
		std::ostringstream line;
		line << "line push handled " << fields.str() << " status=" << response.status << " duration_ms=" << elapsed_ms(started);
		deps_.log(line.str());
		return response;
	};
	const auto result_response = [&](const PushResult& result) {
		fields << " sent=" << result.sent << " failed=" << result.failed;
		Json body = Json::object();
		body["sent"] = result.sent;
		body["failed"] = result.failed;
		return respond(json_response(200, body));
	};

	//登録済みで有効なサービスで、そのチャネルに属するものだけ
	const auto services = channel_services(deps_.targets ? deps_.targets() : std::vector<Target>{}, channel);
	if (std::none_of(services.begin(), services.end(), [&](const Target& t) { return t.name == service; })) {
		return respond(error_response(404, "not_found"));
	}
	const auto token_hash = deps_.push_token_hash ? deps_.push_token_hash(service) : std::nullopt;
	if (!token_hash) return respond(error_response(503, "push_token_not_configured"));
	if (!match_push_token(token_hash, request.header("authorization"))) return respond(error_response(401, "push_token_rejected"));
	if (!(deps_.push_enabled && deps_.push_enabled(service))) return respond(error_response(403, "push_disabled"));

	if (request.body.size() > kMaxPushBodyBytes) return respond(error_response(413, "payload_too_large"));
	const auto parsed = parse_json_bytes(request.body);
	const auto body = parse_push_request(parsed ? *parsed : Json(nullptr));
	if (!body) return respond(error_response(400, "invalid_body"));

	const std::int64_t now = deps_.now();
	const std::string memo_key = channel + "\n" + service + "\n" + body->request_id;
	const auto access_token = (deps_.secrets ? deps_.secrets(channel) : ChannelSecrets{}).channel_access_token;
	auto start = deps_.ledger->begin(memo_key, service, now, access_token.has_value());
	switch (start.kind) {
	case PushLedger::Kind::Replay:
		fields << " replayed=true";
		try {
			return result_response(start.previous.get());
		} catch (...) {
			//前回の送信が途中で失敗した (TS 版の拒否された Promise と同じく、同じ requestId は同じ失敗を返す)
			return respond(error_response(500, "internal_error"));
		}
	case PushLedger::Kind::NotConfigured:
		return respond(error_response(503, "line_channel_not_configured"));
	case PushLedger::Kind::RateLimited:
		return respond(error_response(429, "rate_limited"));
	case PushLedger::Kind::Fresh:
		break;
	}

	PushResult result;
	try {
		std::vector<PushTalkRow> rows;
		for (const auto& row : deps_.talk_links->list()) rows.push_back(PushTalkRow{row.channel, row.talk_id, row.service, row.is_default});
		const auto talks = select_push_talks(rows, channel, service);
		fields << " talks=" << talks.size();
		//トークごとに並行で送る。再送はしない。ログには失敗の status だけを残す (宛先 ID は出さない)
		std::vector<ApiOutcome> outcomes(talks.size());
		run_parallel(talks.size(), kMaxParallel, [&](std::size_t index) {
			try {
				outcomes[index] = deps_.send_push(
					PushRequest{*access_token, talks[index], body->texts, derive_push_retry_key(channel, service, body->request_id, talks[index])});
			} catch (...) {
				outcomes[index] = ApiOutcome{false, std::nullopt};
			}
		});
		std::string failures;
		for (const auto& outcome : outcomes) {
			if (outcome.ok) {
				++result.sent;
			} else {
				++result.failed;
				failures += (failures.empty() ? "" : ",") + status_text(outcome.status);
			}
		}
		if (!failures.empty()) fields << " failed_statuses=[" << failures << "]";
	} catch (...) {
		//紐付けを読めなかった (送っていない)。同じ requestId を待つ要求にも同じ失敗を返す
		start.promise->set_exception(std::current_exception());
		return respond(error_response(500, "internal_error"));
	}
	start.promise->set_value(result);
	return result_response(result);
}

} // namespace concordia::line_webhook
