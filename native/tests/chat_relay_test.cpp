// Domain: discord-chat-relay
// P6c: Discord チャット中継の純粋な部分と中継サービス (TS 版 src/discord-chat-relay/targets.test.ts・relay-service.test.ts・
// notice.test.ts と src/line-webhook/notice-push.test.ts の場合を写す)
#include "chat_relay/payload.hpp"
#include "chat_relay/replies.hpp"
#include "chat_relay/routing.hpp"
#include "chat_relay/secrets.hpp"
#include "chat_relay/service.hpp"
#include "chat_relay/targets.hpp"
#include "line_webhook/notice_push.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <regex>

using namespace concordia;
using namespace concordia::chat_relay;
using lapilli::Json;

namespace {

Json obj(const char* text) { return lapilli::json::parse(text); }
std::string line(const Json& value) { return lapilli::json::stringify(value); }

const std::string kFamily = "123456789012345678";
const std::string kOther = "223456789012345678";
const std::string kThread = "323456789012345678";
const std::string kNotice = "823456789012345678";
//テスト値 (実物ではない)
const std::string kToken = "example-relay-token";

const std::string kMf = line(obj(R"({"name":"mf","url":"http://192.0.2.10:8080/integrations/discord","host":"mf-hook.example.test","channelIds":["123456789012345678"],"enabled":true})"));
const std::string kOff = line(obj(R"({"name":"off","url":"https://off.example.test/hook","channelIds":["223456789012345678"],"enabled":false})"));

std::vector<std::string> names(const std::vector<Target>& targets) {
	std::vector<std::string> out;
	for (const auto& target : targets) out.push_back(target.name);
	return out;
}

bool starts(const std::string& text, const std::string& prefix) { return text.rfind(prefix, 0) == 0; }

std::string repeat(const std::string& unit, std::size_t count) {
	std::string out;
	for (std::size_t i = 0; i < count; ++i) out += unit;
	return out;
}

const auto kNoSession = [](const std::string&) { return false; };

Target mf_target() {
	Target t;
	t.name = "mf";
	t.url = "http://192.0.2.10:8080/integrations/discord";
	t.host = "mf-hook.example.test";
	t.channel_ids = {kFamily};
	t.enabled = true;
	return t;
}

ChatMessage chat_message() {
	ChatMessage m;
	m.message_id = "423456789012345678";
	m.guild_id = "523456789012345678";
	m.channel_id = kThread;
	m.parent_id = kFamily;
	m.author_id = "623456789012345678";
	m.author_display_name = "neco";
	m.text = "今日の連絡帳なに書こう";
	m.mentions_bot = true;
	m.sent_at_ms = 1792306800000;	//2026-10-18T07:00:00.000Z
	return m;
}

Route relay_route(const Target& target, const std::string& channel, std::optional<std::string> thread) {
	Route r;
	r.kind = RouteKind::relay;
	r.target = target;
	r.channel_id = channel;
	r.thread_id = std::move(thread);
	return r;
}

line_webhook::RelayOutcome responded(const std::string& body, int status = 200) {
	line_webhook::RelayOutcome outcome;
	outcome.responded = true;
	outcome.status = status;
	outcome.body = body;
	return outcome;
}

line_webhook::RelayOutcome unreachable(const char* reason) {
	line_webhook::RelayOutcome outcome;
	outcome.reason = reason;
	return outcome;
}

struct Recorder {
	std::vector<line_webhook::RelayInput> inputs;
	line_webhook::RelayOutcome outcome;
	line_webhook::RelayFn fn() {
		return [this](const line_webhook::RelayInput& input) {
			inputs.push_back(input);
			return outcome;
		};
	}
};

RelayService make_service(Recorder& recorder, std::vector<Target> targets, std::optional<std::string> token = kToken,
	line_webhook::NoticePusher push = {}) {
	ServiceDeps deps;
	deps.targets = [targets] { return targets; };
	deps.relay_token = [token](const std::string&) { return token; };
	deps.send = recorder.fn();
	deps.line_push = std::move(push);
	return RelayService(std::move(deps));
}

std::optional<std::string> header(const lapilli::http::Headers& headers, const std::string& name) {
	for (const auto& [key, value] : headers) {
		if (key == name) return value;
	}
	return std::nullopt;
}

} // namespace

//--- 転送先の登録 (dcr-C-1)

LAPILLI_TEST("targets: 正しい項目を転送先として読む (host は任意、noticeChannelIds の省略は空)") {
	const auto parsed = parse_targets({kMf, kOff});
	LAPILLI_CHECK(parsed.errors.empty());
	LAPILLI_CHECK_EQ(parsed.targets.size(), std::size_t{2});
	LAPILLI_CHECK(parsed.targets[0] == mf_target());
	Target off;
	off.name = "off";
	off.url = "https://off.example.test/hook";
	off.channel_ids = {kOther};
	off.enabled = false;
	LAPILLI_CHECK(parsed.targets[1] == off);
}

LAPILLI_TEST("targets: 壊れた項目は採用せず 1 件目: の理由を返す") {
	const std::vector<std::string> broken = {
		"mf http://192.0.2.10/",
		R"({"name":"Mf","url":"http://192.0.2.10/","channelIds":["123456789012345678"],"enabled":true})",
		R"({"name":"mf","url":"ftp://192.0.2.10/","channelIds":["123456789012345678"],"enabled":true})",
		R"({"name":"mf","url":"http://u:p@192.0.2.10/","channelIds":["123456789012345678"],"enabled":true})",
		R"({"name":"mf","url":"http://192.0.2.10/","host":"a.example.test/x","channelIds":["123456789012345678"],"enabled":true})",
		R"({"name":"mf","url":"http://192.0.2.10/","enabled":true})",
		R"({"name":"mf","url":"http://192.0.2.10/","channelIds":[],"enabled":true})",
		R"({"name":"mf","url":"http://192.0.2.10/","channelIds":[123456789012345678],"enabled":true})",
		R"({"name":"mf","url":"http://192.0.2.10/","channelIds":["family"],"enabled":true})",
		R"({"name":"mf","url":"http://192.0.2.10/","channelIds":["123456789012345678","123456789012345678"],"enabled":true})",
		R"({"name":"mf","url":"http://192.0.2.10/","channelIds":["123456789012345678"]})",
		R"({"name":"mf","url":"http://192.0.2.10/","channelIds":["123456789012345678"],"enabled":true,"token":"x"})",
		R"({"name":"mf","url":"http://192.0.2.10/","channelIds":["123456789012345678"],"noticeChannelIds":"823456789012345678","enabled":true})",
		R"({"name":"mf","url":"http://192.0.2.10/","channelIds":["123456789012345678"],"noticeChannelIds":["bus"],"enabled":true})",
		R"({"name":"mf","url":"http://192.0.2.10/","channelIds":["123456789012345678"],"noticeChannelIds":["823456789012345678","823456789012345678"],"enabled":true})",
		R"({"name":"mf","url":"http://192.0.2.10/","channelIds":["123456789012345678"],"noticeChannelIds":["123456789012345678"],"enabled":true})",
	};
	for (const auto& entry : broken) {
		const auto parsed = parse_targets({entry});
		LAPILLI_CHECK(parsed.targets.empty());
		LAPILLI_CHECK_EQ(parsed.errors.size(), std::size_t{1});
		LAPILLI_CHECK(starts(parsed.errors[0], "1 件目: "));
	}
	LAPILLI_CHECK_EQ(parse_targets({broken[11]}).errors[0], std::string("1 件目: 未知のキー \"token\" があります"));
	LAPILLI_CHECK_EQ(parse_targets({broken[15]}).errors[0],
		std::string("1 件目: channelId 123456789012345678 が channelIds と noticeChannelIds の両方にあります"));
}

LAPILLI_TEST("targets: 重複名と他の target に割り当て済みのチャンネル (お知らせを含む) は採用しない") {
	const auto again = line(obj(R"({"name":"mf","url":"http://192.0.2.11/","channelIds":["223456789012345678"],"enabled":true})"));
	auto parsed = parse_targets({kMf, again});
	LAPILLI_CHECK(names(parsed.targets) == std::vector<std::string>{"mf"});
	LAPILLI_CHECK(parsed.errors == std::vector<std::string>{"2 件目: name \"mf\" が重複しています"});
	const auto clash = line(obj(R"({"name":"other","url":"http://192.0.2.11/","channelIds":["223456789012345678","123456789012345678"],"enabled":true})"));
	parsed = parse_targets({kMf, clash});
	LAPILLI_CHECK(names(parsed.targets) == std::vector<std::string>{"mf"});
	LAPILLI_CHECK(parsed.errors == std::vector<std::string>{"2 件目: channelId 123456789012345678 は \"mf\" に割り当て済みです"});
	const auto bus = line(obj(R"({"name":"bus","url":"http://192.0.2.12/","channelIds":["223456789012345678"],"noticeChannelIds":["823456789012345678"],"enabled":true})"));
	const auto clash_notice = line(obj(R"({"name":"other","url":"http://192.0.2.11/","channelIds":["923456789012345678"],"noticeChannelIds":["823456789012345678"],"enabled":true})"));
	const auto clash_chat = line(obj(R"({"name":"third","url":"http://192.0.2.13/","channelIds":["823456789012345678"],"enabled":true})"));
	parsed = parse_targets({bus, clash_notice, clash_chat});
	LAPILLI_CHECK(names(parsed.targets) == std::vector<std::string>{"bus"});
	LAPILLI_CHECK(parsed.targets[0].notice_channel_ids == std::vector<std::string>{kNotice});
	LAPILLI_CHECK(parsed.errors == (std::vector<std::string>{
		"2 件目: channelId 823456789012345678 は \"bus\" に割り当て済みです",
		"3 件目: channelId 823456789012345678 は \"bus\" に割り当て済みです"}));
}

LAPILLI_TEST("targets: 保存の検証と schema_meta の生値の読み取り") {
	LAPILLI_CHECK(!validate_entries({kMf}).has_value());
	const auto error = validate_entries({kMf, "x"});
	LAPILLI_CHECK(error && error->find("2 件目") != std::string::npos);
	LAPILLI_CHECK(names(read_targets(line(Json(std::vector<std::string>{kMf})))) == std::vector<std::string>{"mf"});
	LAPILLI_CHECK(read_targets(std::nullopt).empty());
	LAPILLI_CHECK(read_targets(std::string(" ")).empty());
	LAPILLI_CHECK(read_targets(std::string("{")).empty());
	LAPILLI_CHECK(read_targets(std::string(R"({"a":1})")).empty());
}

//--- 振り分け (dcr-C-2・6)

LAPILLI_TEST("routing: 登録チャンネルとその子スレッドの発言だけを振り、無効・未登録は振らない") {
	const auto targets = parse_targets({kMf, kOff}).targets;
	auto r = route_chat_message(targets, Place{kFamily, std::nullopt}, kNoSession);
	LAPILLI_CHECK(r.kind == RouteKind::relay && r.target.name == "mf" && r.channel_id == kFamily && !r.thread_id);
	r = route_chat_message(targets, Place{kThread, kFamily}, kNoSession);
	LAPILLI_CHECK(r.kind == RouteKind::relay && r.channel_id == kFamily && r.thread_id == std::optional<std::string>(kThread));
	LAPILLI_CHECK(route_chat_message(targets, Place{"999999999999999999", std::nullopt}, kNoSession).kind == RouteKind::none);
	LAPILLI_CHECK(route_chat_message(targets, Place{kOther, std::nullopt}, kNoSession).kind == RouteKind::none);
}

LAPILLI_TEST("routing: セッション中継に割り当て済みなら conflict (スレッド自身でも親でも)") {
	const auto targets = parse_targets({kMf}).targets;
	auto r = route_chat_message(targets, Place{kFamily, std::nullopt}, [](const std::string& id) { return id == kFamily; });
	LAPILLI_CHECK(r.kind == RouteKind::conflict && r.target.name == "mf");
	r = route_chat_message(targets, Place{kThread, kFamily}, [](const std::string& id) { return id == kThread; });
	LAPILLI_CHECK(r.kind == RouteKind::conflict && r.target.name == "mf");
}

LAPILLI_TEST("routing: お知らせはお知らせのチャンネルとその子スレッドだけを振り、発言のチャンネルは振らない") {
	auto target = mf_target();
	target.host.reset();
	target.notice_channel_ids = {kOther};
	auto off = target;
	off.name = "off";
	off.notice_channel_ids = {"623456789012345678"};
	off.enabled = false;
	auto r = route_notice({target}, Place{kOther, std::nullopt}, kNoSession);
	LAPILLI_CHECK(r.kind == RouteKind::relay && r.channel_id == kOther && !r.thread_id);
	r = route_notice({target}, Place{kThread, kOther}, kNoSession);
	LAPILLI_CHECK(r.kind == RouteKind::relay && r.channel_id == kOther && r.thread_id == std::optional<std::string>(kThread));
	LAPILLI_CHECK(route_notice({target}, Place{kFamily, std::nullopt}, kNoSession).kind == RouteKind::none);
	LAPILLI_CHECK(route_notice({off}, Place{"623456789012345678", std::nullopt}, kNoSession).kind == RouteKind::none);
	LAPILLI_CHECK(route_notice({target}, Place{kOther, std::nullopt}, [](const std::string& id) { return id == kOther; }).kind == RouteKind::conflict);
}

//--- お知らせの拾い分けと本文 (dcr-C-7)

LAPILLI_TEST("notice: 他の bot・webhook の投稿だけを拾い、人・システム・自分・READY 前は拾わない") {
	const std::string self = "723456789012345678";
	const std::string bus = "923456789012345678";
	const NoticeAuthorFacts facts{bus, true, std::nullopt, false};
	LAPILLI_CHECK(is_notice_author(facts, self));
	LAPILLI_CHECK(is_notice_author(NoticeAuthorFacts{bus, false, bus, false}, self));
	LAPILLI_CHECK(!is_notice_author(NoticeAuthorFacts{bus, false, std::nullopt, false}, self));
	LAPILLI_CHECK(!is_notice_author(NoticeAuthorFacts{bus, true, std::nullopt, true}, self));
	LAPILLI_CHECK(!is_notice_author(NoticeAuthorFacts{self, true, std::nullopt, false}, self));
	LAPILLI_CHECK(!is_notice_author(facts, std::nullopt));
}

LAPILLI_TEST("notice: 版 1 に kind: notice を足し、埋め込みは文字部分だけ。中身が無ければ送らない") {
	NoticeMessage notice;
	notice.message_id = "423456789012345678";
	notice.guild_id = "523456789012345678";
	notice.author_id = "923456789012345678";
	notice.author_display_name = "おおぞらバス";
	notice.webhook_id = "923456789012345678";
	notice.text = "バスが 5 分遅れています";
	notice.embeds = {NoticeEmbed{"運行情報", std::nullopt, {NoticeEmbedField{"便", "朝便"}}}};
	notice.sent_at_ms = 1792393200000;	//2026-10-19T07:00:00.000Z
	const auto payload = build_notice_payload(notice, kNotice, std::nullopt);
	LAPILLI_CHECK_EQ(line(payload), line(obj(R"({"version":1,"kind":"notice","messageId":"423456789012345678","channelId":"823456789012345678",
		"threadId":null,"guildId":"523456789012345678",
		"author":{"id":"923456789012345678","displayName":"おおぞらバス","bot":true,"webhookId":"923456789012345678"},
		"text":"バスが 5 分遅れています","embeds":[{"title":"運行情報","description":null,"fields":[{"name":"便","value":"朝便"}]}],
		"sentAt":"2026-10-19T07:00:00.000Z"})")));
	LAPILLI_CHECK(!has_notice_content(" ", {}));
	LAPILLI_CHECK(!has_notice_content("", {NoticeEmbed{std::nullopt, " ", {}}}));
	LAPILLI_CHECK(has_notice_content("", {NoticeEmbed{std::nullopt, "遅延", {}}}));
	LAPILLI_CHECK(has_notice_content("", {NoticeEmbed{std::nullopt, std::nullopt, {NoticeEmbedField{"", "朝便"}}}}));
}

//--- 応答の解釈 (dcr-C-4・8)

LAPILLI_TEST("replies: 0〜5 件・各 1〜2000 字 (UTF-16 で数える) の text だけを受け付ける") {
	LAPILLI_CHECK(parse_replies(R"({"replies":[]})") == std::optional<std::vector<std::string>>(std::vector<std::string>{}));
	const auto long_ok = repeat("a", 2000);
	LAPILLI_CHECK(parse_replies(line(obj(("{\"replies\":[{\"text\":\"" + long_ok + "\"}]}").c_str()))) ==
		std::optional<std::vector<std::string>>(std::vector<std::string>{long_ok}));
	LAPILLI_CHECK_EQ(parse_replies(R"({"replies":[{"text":"x"},{"text":"x"},{"text":"x"},{"text":"x"},{"text":"x"}]})")->size(), std::size_t{5});
	//「あ」は UTF-16 で 1 単位、絵文字は 2 単位
	LAPILLI_CHECK(parse_replies("{\"replies\":[{\"text\":\"" + repeat("あ", 2000) + "\"}]}").has_value());
	LAPILLI_CHECK(!parse_replies("{\"replies\":[{\"text\":\"" + repeat("\xF0\x9F\x98\x80", 1001) + "\"}]}").has_value());
	for (const std::string& bad : {std::string("nope"), std::string("{}"),
			std::string(R"({"replies":[{"text":"x"},{"text":"x"},{"text":"x"},{"text":"x"},{"text":"x"},{"text":"x"}]})"),
			std::string(R"({"replies":[{"text":""}]})"), "{\"replies\":[{\"text\":\"" + repeat("a", 2001) + "\"}]}",
			std::string(R"({"replies":[{"text":1}]})"), std::string(R"([{"text":"x"}])")}) {
		LAPILLI_CHECK(!parse_replies(bad).has_value());
	}
}

LAPILLI_TEST("replies: お知らせへの応答は replies と linePush (省略は空、0〜3 件、各 1〜1000 字)") {
	LAPILLI_CHECK(parse_notice_answer(R"({"replies":[],"linePush":[{"text":"バスが遅れています"}]})") ==
		std::optional<NoticeAnswer>(NoticeAnswer{{}, {"バスが遅れています"}}));
	LAPILLI_CHECK(parse_notice_answer(R"({"replies":[{"text":"受け取りました"}]})") == std::optional<NoticeAnswer>(NoticeAnswer{{"受け取りました"}, {}}));
	for (const std::string& bad : {std::string("{"), std::string(R"({"linePush":[]})"),
			std::string(R"({"replies":[],"linePush":[{"text":"a"},{"text":"b"},{"text":"c"},{"text":"d"}]})"),
			"{\"replies\":[],\"linePush\":[{\"text\":\"" + repeat("あ", 1001) + "\"}]}",
			std::string(R"({"replies":[],"linePush":[{"text":""}]})"), std::string(R"({"replies":[],"linePush":{"text":"a"}})"),
			std::string(R"({"replies":[],"linePush":null})")}) {
		LAPILLI_CHECK(!parse_notice_answer(bad).has_value());
	}
}

//--- 中継トークン (dcr-C-5・DCR-INV-10)

LAPILLI_TEST("secrets: discord_chat_relay.<target>.relay_token に置き、状態は真偽値だけ。復号できない値は未設定") {
	line_webhook::MemorySettings store;
	LAPILLI_CHECK(!relay_token_set(store, "mf"));
	store.set(secret_key("mf", "relay_token"), kToken);
	LAPILLI_CHECK(store.rows.size() == 1 && store.rows.begin()->first == "discord_chat_relay.mf.relay_token");
	LAPILLI_CHECK(chat_relay::read_relay_token(store, "mf") == std::optional<std::string>(kToken));
	LAPILLI_CHECK(relay_token_set(store, "mf"));
	store.broken = true;
	LAPILLI_CHECK(!chat_relay::read_relay_token(store, "mf").has_value());
	store.broken = false;
	store.set(secret_key("mf", "relay_token"), "");
	LAPILLI_CHECK(!relay_token_set(store, "mf"));
	LAPILLI_CHECK(!chat_relay::read_relay_token(store, "Bad Name").has_value());
	LAPILLI_CHECK_THROWS_AS(secret_key("Bad", "relay_token"), std::invalid_argument);
	LAPILLI_CHECK(is_secret_field("relay_token") && !is_secret_field("channel_secret"));
}

//--- 1 回だけ転送 (DCR-INV-03)

LAPILLI_TEST("ledger: 上限を超えたら古いものから忘れる") {
	MessageLedger ledger(2);
	LAPILLI_CHECK(ledger.claim("a"));
	LAPILLI_CHECK(ledger.claim("b"));
	LAPILLI_CHECK(!ledger.claim("a"));
	LAPILLI_CHECK(ledger.claim("c"));
	LAPILLI_CHECK(ledger.claim("a"));
}

//--- 転送 (DCR-INV-06・07・09)

LAPILLI_TEST("service: 取り決めの本文と許可リストのヘッダで転送し、返事を返す") {
	Recorder recorder;
	recorder.outcome = responded(R"({"replies":[{"text":"どうぞ"},{"text":"例: 公園"}]})");
	auto service = make_service(recorder, {mf_target()});
	const auto result = service.forward(chat_message(), relay_route(mf_target(), kFamily, kThread));
	LAPILLI_CHECK(result.kind == ResultKind::replied && result.target == "mf");
	LAPILLI_CHECK(result.replies == (std::vector<std::string>{"どうぞ", "例: 公園"}));
	LAPILLI_CHECK_EQ(recorder.inputs.size(), std::size_t{1});
	const auto& input = recorder.inputs[0];
	LAPILLI_CHECK_EQ(input.url, mf_target().url);
	LAPILLI_CHECK_EQ(input.body, line(obj(R"({"version":1,"messageId":"423456789012345678","channelId":"123456789012345678",
		"threadId":"323456789012345678","guildId":"523456789012345678","author":{"id":"623456789012345678","displayName":"neco"},
		"text":"今日の連絡帳なに書こう","mentionsBot":true,"sentAt":"2026-10-18T07:00:00.000Z"})")));
	const lapilli::http::Headers expected{{"content-type", "application/json"}, {"authorization", "Bearer " + kToken},
		{"x-concordia-discord-target", "mf"}, {"content-length", std::to_string(input.body.size())}, {"host", "mf-hook.example.test"}};
	LAPILLI_CHECK(input.headers == expected);
	LAPILLI_CHECK_EQ(input.user_agent, std::string("concordia-discord-relay"));
	LAPILLI_CHECK(input.timeout == line_webhook::kRelayTimeout);
}

LAPILLI_TEST("service: host が無ければ Host を付けない") {
	auto target = mf_target();
	target.host.reset();
	const auto headers = build_relay_headers(target, kToken, 10);
	LAPILLI_CHECK(!header(headers, "host").has_value());
	LAPILLI_CHECK_EQ(headers.size(), std::size_t{4});
	LAPILLI_CHECK(header(headers, "content-length") == std::optional<std::string>("10"));
}

LAPILLI_TEST("service: 同じ messageId は 1 回だけ転送する (結果不明でも再送しない)") {
	Recorder recorder;
	recorder.outcome = unreachable("timeout");
	auto service = make_service(recorder, {mf_target()});
	const auto route = relay_route(mf_target(), kFamily, kThread);
	const auto first = service.forward(chat_message(), route);
	LAPILLI_CHECK(first.kind == ResultKind::failed && first.failure == Failure::timeout && !first.status);
	LAPILLI_CHECK(service.forward(chat_message(), route).kind == ResultKind::duplicate);
	LAPILLI_CHECK_EQ(recorder.inputs.size(), std::size_t{1});
}

LAPILLI_TEST("service: 中継トークンが未設定なら転送しない") {
	Recorder recorder;
	recorder.outcome = responded(R"({"replies":[]})");
	auto service = make_service(recorder, {mf_target()}, std::nullopt);
	const auto result = service.forward(chat_message(), relay_route(mf_target(), kFamily, std::nullopt));
	LAPILLI_CHECK(result.kind == ResultKind::failed && result.failure == Failure::relay_token_missing && !result.status);
	LAPILLI_CHECK(recorder.inputs.empty());
}

LAPILLI_TEST("service: 2xx 以外・接続失敗・大きすぎ・形の違う JSON は失敗種別だけを返す") {
	struct Case {
		line_webhook::RelayOutcome outcome;
		Failure failure;
		std::optional<int> status;
	};
	const std::vector<Case> cases = {
		{responded(R"({"error":"relay_token_rejected"})", 401), Failure::upstream_status, 401},
		{unreachable("connect"), Failure::connect, std::nullopt},
		{unreachable("response_too_large"), Failure::response_too_large, std::nullopt},
		{responded(R"({"replies":[{"text":""}]})"), Failure::invalid_response, 200},
	};
	for (const auto& c : cases) {
		Recorder recorder;
		recorder.outcome = c.outcome;
		auto service = make_service(recorder, {mf_target()});
		const auto result = service.forward(chat_message(), relay_route(mf_target(), kFamily, std::nullopt));
		LAPILLI_CHECK(result.kind == ResultKind::failed && result.failure == c.failure && result.status == c.status);
		LAPILLI_CHECK(result.replies.empty());
	}
	LAPILLI_CHECK_EQ(std::string(failure_name(Failure::response_too_large)), std::string("response_too_large"));
}

LAPILLI_TEST("service: 設定は呼び出しごとに読む") {
	int reads = 0;
	ServiceDeps deps;
	deps.targets = [&reads] {
		++reads;
		return std::vector<Target>{mf_target()};
	};
	RelayService service(std::move(deps));
	service.targets();
	service.targets();
	LAPILLI_CHECK_EQ(reads, 2);
}

//--- お知らせの転送と push の依頼 (DCR-INV-14・15)

namespace {

NoticeMessage bus_notice() {
	NoticeMessage notice;
	notice.message_id = "423456789012345678";
	notice.guild_id = "523456789012345678";
	notice.author_id = "923456789012345678";
	notice.author_display_name = "おおぞらバス";
	notice.webhook_id = "923456789012345678";
	notice.text = "バスが 5 分遅れています";
	notice.embeds = {NoticeEmbed{"運行情報", std::nullopt, {NoticeEmbedField{"便", "朝便"}}}};
	notice.sent_at_ms = 1792393200000;
	return notice;
}

Target notice_target() {
	auto target = mf_target();
	target.host.reset();
	target.notice_channel_ids = {kNotice};
	return target;
}

} // namespace

LAPILLI_TEST("service: kind: notice の本文を target の url へ送り、linePush を target 名の LINE サービスへ頼む") {
	Recorder recorder;
	recorder.outcome = responded(R"({"replies":[],"linePush":[{"text":"バスが遅れています"}]})");
	std::vector<line_webhook::NoticePushRequest> asked;
	auto service = make_service(recorder, {notice_target()}, kToken, [&asked](const line_webhook::NoticePushRequest& request) {
		asked.push_back(request);
		return line_webhook::NoticePushReport{"", 2, 2, {}};
	});
	const auto result = service.forward_notice(bus_notice(), relay_route(notice_target(), kNotice, std::nullopt));
	LAPILLI_CHECK(result.kind == ResultKind::replied && result.replies.empty());
	LAPILLI_CHECK(result.line_push == std::optional<line_webhook::NoticePushReport>(line_webhook::NoticePushReport{"", 2, 2, {}}));
	const auto body = lapilli::json::parse(recorder.inputs.at(0).body);
	LAPILLI_CHECK(body["kind"] == "notice" && body["channelId"] == kNotice && body["version"] == 1);
	LAPILLI_CHECK(header(recorder.inputs[0].headers, "x-concordia-discord-target") == std::optional<std::string>("mf"));
	LAPILLI_CHECK_EQ(asked.size(), std::size_t{1});
	LAPILLI_CHECK(asked[0].service == "mf" && asked[0].message_id == "423456789012345678" &&
		asked[0].texts == std::vector<std::string>{"バスが遅れています"});
}

LAPILLI_TEST("service: linePush が無ければ push を頼まず、形の違う応答・結果不明は push も再送もしない") {
	int pushes = 0;
	const auto pusher = [&pushes](const line_webhook::NoticePushRequest&) {
		++pushes;
		return line_webhook::NoticePushReport{};
	};
	{
		Recorder recorder;
		recorder.outcome = responded(R"({"replies":[{"text":"受け取りました"}]})");
		auto service = make_service(recorder, {notice_target()}, kToken, pusher);
		const auto result = service.forward_notice(bus_notice(), relay_route(notice_target(), kNotice, std::nullopt));
		LAPILLI_CHECK(result.kind == ResultKind::replied && result.replies == std::vector<std::string>{"受け取りました"} && !result.line_push);
	}
	for (const auto& outcome : {responded(R"({"replies":[],"linePush":[{"text":""}]})"), unreachable("timeout")}) {
		Recorder recorder;
		recorder.outcome = outcome;
		auto service = make_service(recorder, {notice_target()}, kToken, pusher);
		const auto route = relay_route(notice_target(), kNotice, std::nullopt);
		const auto first = service.forward_notice(bus_notice(), route);
		LAPILLI_CHECK(first.kind == ResultKind::failed);
		LAPILLI_CHECK(first.failure == (outcome.responded ? Failure::invalid_response : Failure::timeout));
		LAPILLI_CHECK(service.forward_notice(bus_notice(), route).kind == ResultKind::duplicate);
		LAPILLI_CHECK_EQ(recorder.inputs.size(), std::size_t{1});
	}
	LAPILLI_CHECK_EQ(pushes, 0);
	Recorder recorder;
	recorder.outcome = responded(R"({"error":"x"})", 503);
	auto service = make_service(recorder, {notice_target()});
	const auto failed = service.forward_notice(bus_notice(), relay_route(notice_target(), kNotice, std::nullopt));
	LAPILLI_CHECK(failed.kind == ResultKind::failed && failed.failure == Failure::upstream_status && failed.status == std::optional<int>(503));
}

//--- お知らせの push (LINE-WH-INV-28〜30、line-wh-C-19)

namespace {

const std::string kGroupA = "C0000000000000000000000000000000a";
const std::string kGroupB = "C0000000000000000000000000000000b";
const std::string kAccessToken = "example-channel-access-token";

line_webhook::NoticePushTarget line_service(const std::string& name, bool enabled = true, bool push_enabled = true) {
	line_webhook::Target target;
	target.name = name;
	target.url = "http://192.0.2.10/hook";
	target.enabled = enabled;
	target.channel = "ludiars";
	return line_webhook::NoticePushTarget{target, push_enabled};
}

line_webhook::PushTalkRow link(const std::string& talk, const std::string& service = "mf", bool is_default = true,
	const std::string& channel = "ludiars") {
	return line_webhook::PushTalkRow{channel, talk, service, is_default};
}

} // namespace

LAPILLI_TEST("notice push: そのサービスをふだんの相手にしているそのチャネルのトークだけを重複なく選び、未登録・停止・不許可は送らない") {
	const std::vector<line_webhook::PushTalkRow> links = {link(kGroupA), link(kGroupB), link(kGroupA, "mm"),
		link("C0000000000000000000000000000000c", "mf", false), link("C0000000000000000000000000000000d", "mf", true, "other"), link(kGroupA)};
	const auto talks = line_webhook::resolve_notice_push_talks({line_service("mf"), line_service("mm")}, links, "mf");
	LAPILLI_CHECK(talks == (line_webhook::NoticePushTalks{"", "ludiars", {kGroupA, kGroupB}}));
	LAPILLI_CHECK(line_webhook::resolve_notice_push_talks({line_service("mf")}, {}, "mf") == (line_webhook::NoticePushTalks{"", "ludiars", {}}));
	LAPILLI_CHECK_EQ(line_webhook::resolve_notice_push_talks({line_service("mm")}, links, "mf").skipped, std::string("unknown_service"));
	LAPILLI_CHECK_EQ(line_webhook::resolve_notice_push_talks({line_service("mf", false)}, links, "mf").skipped, std::string("service_disabled"));
	LAPILLI_CHECK_EQ(line_webhook::resolve_notice_push_talks({line_service("mf", true, false)}, links, "mf").skipped, std::string("push_disabled"));
}

LAPILLI_TEST("notice push: retry key は messageId と番号から決まる UUID") {
	const auto key = line_webhook::notice_push_retry_key("ludiars", "mf", "423456789012345678", 0);
	LAPILLI_CHECK(std::regex_match(key, std::regex("^[0-9a-f]{8}-[0-9a-f]{4}-5[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$")));
	LAPILLI_CHECK_EQ(line_webhook::notice_push_retry_key("ludiars", "mf", "423456789012345678", 0), key);
	LAPILLI_CHECK(line_webhook::notice_push_retry_key("ludiars", "mf", "423456789012345678", 1) != key);
	LAPILLI_CHECK(line_webhook::notice_push_retry_key("ludiars", "mf", "423456789012345679", 0) != key);
	LAPILLI_CHECK_EQ(key, line_webhook::derive_push_retry_key("ludiars", "mf", "discord-notice:423456789012345678", "0"));
}

namespace {

struct PushSetup {
	std::vector<line_webhook::NoticePushTarget> targets = {line_service("mf")};
	std::vector<line_webhook::PushTalkRow> links = {link(kGroupA), link(kGroupB)};
	std::optional<std::string> token = kAccessToken;
	std::vector<line_webhook::PushRequest> sent;
	std::function<line_webhook::ApiOutcome(const line_webhook::PushRequest&)> answer = [](const line_webhook::PushRequest&) {
		return line_webhook::ApiOutcome{true, std::nullopt};
	};
	line_webhook::NoticePusher pusher() {
		line_webhook::NoticePushDeps deps;
		deps.targets = [this] { return targets; };
		deps.talk_links = [this] { return links; };
		deps.access_token = [this](const std::string&) { return token; };
		deps.send = [this](const line_webhook::PushRequest& request) {
			sent.push_back(request);
			return answer(request);
		};
		return line_webhook::make_notice_pusher(std::move(deps));
	}
};

} // namespace

LAPILLI_TEST("notice push: 宛先のトークごとに 1 回ずつ、番号ごとに違う X-Line-Retry-Key で送る") {
	PushSetup s;
	const auto report = s.pusher()(line_webhook::NoticePushRequest{"mf", "423456789012345678", {"バスが遅れています"}});
	LAPILLI_CHECK(report == (line_webhook::NoticePushReport{"", 2, 2, {}}));
	LAPILLI_CHECK_EQ(s.sent.size(), std::size_t{2});
	LAPILLI_CHECK(s.sent[0].access_token == kAccessToken && s.sent[0].to == kGroupA && s.sent[0].texts == std::vector<std::string>{"バスが遅れています"});
	LAPILLI_CHECK_EQ(s.sent[0].retry_key, line_webhook::notice_push_retry_key("ludiars", "mf", "423456789012345678", 0));
	LAPILLI_CHECK(s.sent[1].to == kGroupB);
	LAPILLI_CHECK_EQ(s.sent[1].retry_key, line_webhook::notice_push_retry_key("ludiars", "mf", "423456789012345678", 1));
}

LAPILLI_TEST("notice push: 失敗は再送せず status だけを集計し、停止は次の通知から効く") {
	PushSetup s;
	s.answer = [](const line_webhook::PushRequest& request) {
		return request.to == kGroupA ? line_webhook::ApiOutcome{false, 429} : line_webhook::ApiOutcome{false, std::nullopt};
	};
	auto push = s.pusher();
	LAPILLI_CHECK(push(line_webhook::NoticePushRequest{"mf", "1", {"x"}}) == (line_webhook::NoticePushReport{"", 2, 0, {429, std::nullopt}}));
	LAPILLI_CHECK_EQ(s.sent.size(), std::size_t{2});
	s.targets = {line_service("mf", true, false)};
	LAPILLI_CHECK_EQ(push(line_webhook::NoticePushRequest{"mf", "2", {"x"}}).skipped, std::string("push_disabled"));
	LAPILLI_CHECK_EQ(s.sent.size(), std::size_t{2});
}

LAPILLI_TEST("notice push: トークが無い・チャネルアクセストークンが無ければ送らない") {
	PushSetup empty;
	empty.links.clear();
	LAPILLI_CHECK(empty.pusher()(line_webhook::NoticePushRequest{"mf", "1", {"x"}}) == (line_webhook::NoticePushReport{"", 0, 0, {}}));
	LAPILLI_CHECK(empty.sent.empty());
	PushSetup no_token;
	no_token.token.reset();
	LAPILLI_CHECK_EQ(no_token.pusher()(line_webhook::NoticePushRequest{"mf", "1", {"x"}}).skipped, std::string("channel_access_token_missing"));
	LAPILLI_CHECK(no_token.sent.empty());
}
