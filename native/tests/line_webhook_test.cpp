// Domain: line-webhook-relay
// P6c: LINE の中継の純粋な部分 (TS 版 src/line-webhook/targets.test.ts・routing.test.ts・reply-shaping.test.ts・
// push.test.ts の場合を写す。署名と転送の頭は signature / relay-headers の取り決めから)
#include "line_webhook/line_api.hpp"
#include "line_webhook/push.hpp"
#include "line_webhook/relay.hpp"
#include "line_webhook/replies.hpp"
#include "line_webhook/routing.hpp"
#include "line_webhook/secrets.hpp"
#include "line_webhook/targets.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <algorithm>
#include <regex>

using namespace concordia::line_webhook;
using lapilli::Json;

namespace {

Json obj(const char* text) { return lapilli::json::parse(text); }

std::string line(const Json& value) { return lapilli::json::stringify(value); }

const std::string kMf = line(obj(R"({"name":"mf","url":"http://192.0.2.10:8080/integrations/line/webhook","host":"mf-hook.example.test","enabled":true})"));
const std::string kOff = line(obj(R"({"name":"off","url":"https://off.example.test/hook","enabled":false})"));
const std::string kSharedMf = line(obj(R"({"name":"mf","url":"http://192.0.2.10/hook","enabled":true,"channel":"ludiars","keywords":["おてつだい"]})"));
const std::string kSharedMm = line(obj(R"({"name":"mm","url":"http://192.0.2.11/hook","enabled":true,"channel":"ludiars","keywords":[" メモリア "]})"));
const std::string kSharedOff = line(obj(R"({"name":"old","url":"http://192.0.2.12/hook","enabled":false,"channel":"ludiars"})"));

std::vector<std::string> names(const std::vector<Target>& targets) {
	std::vector<std::string> out;
	for (const auto& target : targets) out.push_back(target.name);
	return out;
}

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

//テスト値 (実物ではない)
const std::string kGroup = "C0000000000000000000000000000000a";
const std::string kOtherGroup = "C0000000000000000000000000000000b";
const std::string kUser = "U0000000000000000000000000000000c";

Target service(const std::string& name, std::vector<std::string> keywords = {}) {
	Target t;
	t.name = name;
	t.url = "http://192.0.2.10/" + name;
	t.enabled = true;
	t.channel = "ludiars";
	t.keywords = std::move(keywords);
	return t;
}

const Target kServiceMf = service("mf", {"おてつだい", "MF"});
const Target kServiceMm = service("mm", {"メモリア", "MFX"});
const std::vector<Target> kServices = {kServiceMf, kServiceMm};

Json text_event(const std::string& body, const std::string& talk = kGroup, const Json& extra = Json::object()) {
	Json event = Json::object();
	event["type"] = "message";
	event["replyToken"] = "reply-token-1";
	event["source"] = {{"type", "group"}, {"groupId", talk}, {"userId", kUser}};
	Json message = {{"type", "text"}, {"id", "1"}, {"text", body}};
	for (const auto& [key, value] : extra.items()) message[key] = value;
	event["message"] = std::move(message);
	return event;
}

TalkLinksOf no_links() {
	return [](const std::string&) { return std::vector<TalkLink>{}; };
}

TalkLinksOf mf_default() {
	return [](const std::string& talk) {
		if (talk == kGroup) return std::vector<TalkLink>{{"mf", true}, {"mm", false}};
		return std::vector<TalkLink>{};
	};
}

//[service, talk, events, link] を 1 行の文字列にしたもの
std::vector<std::string> summary(const std::vector<Json>& events, const TalkLinksOf& links = no_links(), const std::vector<Target>& services = kServices) {
	std::vector<std::string> out;
	for (const auto& delivery : route_events(events, services, links)) {
		out.push_back(delivery.service.name + "|" + delivery.talk.id + "|" + std::to_string(delivery.events.size()) + "|"
			+ (delivery.link_requested ? "link" : "-"));
	}
	return out;
}

Json message_text(const std::string& text) { return {{"type", "text"}, {"text", text}}; }

} // namespace

// ---- targets

LAPILLI_TEST("targets: channel の無い既存行は name をチャネル名とみなし、呼びかけの言葉は無し") {
	const auto parsed = parse_targets({kMf, kOff});
	LAPILLI_CHECK(parsed.errors.empty());
	LAPILLI_CHECK_EQ(parsed.targets.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(parsed.targets[0].name, std::string("mf"));
	LAPILLI_CHECK_EQ(parsed.targets[0].url, std::string("http://192.0.2.10:8080/integrations/line/webhook"));
	LAPILLI_CHECK(parsed.targets[0].host == std::optional<std::string>("mf-hook.example.test"));
	LAPILLI_CHECK(parsed.targets[0].enabled);
	LAPILLI_CHECK_EQ(parsed.targets[0].channel, std::string("mf"));
	LAPILLI_CHECK(parsed.targets[0].keywords.empty());
	LAPILLI_CHECK(!parsed.targets[1].host.has_value());
	LAPILLI_CHECK(!parsed.targets[1].enabled);
	LAPILLI_CHECK_EQ(parsed.targets[1].channel, std::string("off"));
}

LAPILLI_TEST("targets: channel と keywords を読み、言葉の前後の空白は落とす") {
	const auto parsed = parse_targets({kSharedMf, kSharedMm});
	LAPILLI_CHECK(parsed.errors.empty());
	LAPILLI_CHECK_EQ(parsed.targets[0].channel, std::string("ludiars"));
	LAPILLI_CHECK(parsed.targets[0].keywords == std::vector<std::string>{"おてつだい"});
	LAPILLI_CHECK(parsed.targets[1].keywords == std::vector<std::string>{"メモリア"});
}

LAPILLI_TEST("targets: 壊れた項目は登録に入れず「1 件目: 」で始まる理由を返す") {
	const std::vector<std::string> broken = {
		"mf http://192.0.2.10/",
		line(obj(R"({"name":"Mf","url":"http://192.0.2.10/","enabled":true})")),
		line(obj(R"({"name":"m_f","url":"http://192.0.2.10/","enabled":true})")),
		line(obj(R"({"name":"mf","url":"ftp://192.0.2.10/","enabled":true})")),
		line(obj(R"({"name":"mf","url":"http://u:p@192.0.2.10/","enabled":true})")),
		line(obj(R"({"name":"mf","url":"http://192.0.2.10/","host":"a.example.test/x","enabled":true})")),
		line(obj(R"({"name":"mf","url":"http://192.0.2.10/"})")),
		line(obj(R"({"name":"mf","url":"http://192.0.2.10/","enabled":true,"secret":"x"})")),
		line(obj(R"({"name":"mf","url":"http://192.0.2.10/","enabled":true,"channel":"Shared!"})")),
		line(obj(R"({"name":"mf","url":"http://192.0.2.10/","enabled":true,"keywords":"おてつだい"})")),
		line(obj(R"({"name":"mf","url":"http://192.0.2.10/","enabled":true,"keywords":[" "]})")),
	};
	for (const auto& entry : broken) {
		const auto parsed = parse_targets({entry});
		LAPILLI_CHECK(parsed.targets.empty());
		LAPILLI_CHECK_EQ(parsed.errors.size(), std::size_t{1});
		LAPILLI_CHECK(!parsed.errors.empty() && parsed.errors[0].rfind("1 件目: ", 0) == 0);
	}
}

LAPILLI_TEST("targets: 重複した名前は後の方を捨てる") {
	const auto parsed = parse_targets({kMf, kMf});
	LAPILLI_CHECK(names(parsed.targets) == std::vector<std::string>{"mf"});
	LAPILLI_CHECK_EQ(parsed.errors.size(), std::size_t{1});
	LAPILLI_CHECK(contains(parsed.errors[0], "重複"));
}

LAPILLI_TEST("targets: channel_services はそのチャネルの enabled だけを設定順、一覧は enabled を問わず初出順") {
	auto solo = kMf;
	solo.replace(solo.find("\"mf\""), 4, "\"solo\"");
	const auto targets = parse_targets({kSharedMf, solo, kSharedOff, kSharedMm}).targets;
	LAPILLI_CHECK(names(channel_services(targets, "ludiars")) == (std::vector<std::string>{"mf", "mm"}));
	LAPILLI_CHECK(names(channel_services(targets, "solo")) == std::vector<std::string>{"solo"});
	LAPILLI_CHECK(channel_services(targets, "unknown").empty());
	LAPILLI_CHECK(channel_services(targets, "ludiars/extra").empty());
	LAPILLI_CHECK(channel_services(targets, "").empty());
	LAPILLI_CHECK(list_channels(targets) == (std::vector<std::string>{"ludiars", "solo"}));
}

LAPILLI_TEST("targets: normalize_keywords は前後の空白を落とし、壊れていれば理由を返す") {
	const auto ok = normalize_keywords(obj(R"([" おてつだい ","ごほうび"])"));
	LAPILLI_CHECK(std::get<std::vector<std::string>>(ok) == (std::vector<std::string>{"おてつだい", "ごほうび"}));
	LAPILLI_CHECK(std::get<std::vector<std::string>>(normalize_keywords(Json::array())).empty());
	LAPILLI_CHECK(contains(std::get<std::string>(normalize_keywords(Json("おてつだい"))), "配列"));
	LAPILLI_CHECK(contains(std::get<std::string>(normalize_keywords(obj(R"(["a","a"])"))), "重複"));
	LAPILLI_CHECK(contains(std::get<std::string>(normalize_keywords(Json::array({std::string(33, 'x')}))), "文字"));
	Json many = Json::array();
	for (int i = 0; i < 21; ++i) many.push_back("w" + std::to_string(i));
	LAPILLI_CHECK(contains(std::get<std::string>(normalize_keywords(many)), "個まで"));
	//undefined (null) も配列ではない
	LAPILLI_CHECK(std::holds_alternative<std::string>(normalize_keywords(Json())));
}

LAPILLI_TEST("targets: replace_target_keywords は該当サービスの行の keywords だけを書き換える") {
	const std::string raw = line(Json::array({kMf, kSharedMm}));
	const auto next = replace_target_keywords(raw, "mf", {"おてつだい"});
	LAPILLI_CHECK(next.has_value());
	LAPILLI_CHECK_EQ((*next)[1], kSharedMm);
	auto expected = obj(kMf.c_str());
	expected["keywords"] = Json::array({"おてつだい"});
	LAPILLI_CHECK_EQ((*next)[0], line(expected));
	LAPILLI_CHECK(!validate_entries(*next).has_value());
	LAPILLI_CHECK(!replace_target_keywords(raw, "unknown", {}).has_value());
	LAPILLI_CHECK(!replace_target_keywords(std::string("not json"), "mf", {}).has_value());
}

LAPILLI_TEST("targets: 保存の検証と schema_meta の生値の読み") {
	LAPILLI_CHECK(!validate_entries({kMf, kOff}).has_value());
	const auto error = validate_entries({kMf, "{"});
	LAPILLI_CHECK(error.has_value() && contains(*error, "2 件目"));
	LAPILLI_CHECK(names(read_targets(line(Json::array({kMf})))) == std::vector<std::string>{"mf"});
	LAPILLI_CHECK(read_targets(std::nullopt).empty());
	LAPILLI_CHECK(read_targets(std::string("not json")).empty());
	Json wrapped = Json::object();
	wrapped["mf"] = kMf;
	LAPILLI_CHECK(read_targets(line(wrapped)).empty());
}

// ---- routing

LAPILLI_TEST("routing: ボットへのメンション部分と先頭の空白を除く (ほかの人へのメンションは残す)") {
	const auto message = obj(R"({"type":"text","text":"@ボット　おてつだい @たろう","mention":{"mentionees":[
		{"index":0,"length":4,"type":"user","isSelf":true},{"index":11,"length":4,"type":"user","isSelf":false}]}})");
	LAPILLI_CHECK_EQ(routing_text(message), std::string("おてつだい @たろう"));
	LAPILLI_CHECK_EQ(routing_text(obj(R"({"type":"text","text":" 　メモリア きょう"})")), std::string("メモリア きょう"));
}

LAPILLI_TEST("routing: 呼びかけの言葉は長い方、同じ長さなら設定順で先") {
	LAPILLI_CHECK(match_service_keyword("MFX のこと", kServices) == std::optional<std::size_t>(1));
	LAPILLI_CHECK(match_service_keyword("MF のこと", kServices) == std::optional<std::size_t>(0));
	const std::vector<Target> tie = {service("a", {"よぶ"}), service("b", {"よぶ"})};
	LAPILLI_CHECK(match_service_keyword("よぶよ", tie) == std::optional<std::size_t>(0));
	LAPILLI_CHECK(!match_service_keyword("きょうはおてつだい", kServices).has_value());
	LAPILLI_CHECK(!match_service_keyword("", kServices).has_value());
}

LAPILLI_TEST("routing: つなぐ <コード> の判定") {
	for (const char* yes : {"つなぐ 1234", "つなぐ１２３４", "つなぐ　1 2 3", "つなぐ 1234 "}) LAPILLI_CHECK(is_link_command(yes));
	for (const char* no : {"つなぐ", "つなぐ abc", "つなぐ 12a", "つないで 12", "あとで つなぐ 12"}) LAPILLI_CHECK(!is_link_command(no));
}

LAPILLI_TEST("routing: 呼びかけの言葉で始まる発言はそのサービスだけへ、無ければふだんの相手だけへ") {
	const auto mention = obj(R"({"mention":{"mentionees":[{"index":0,"length":4,"type":"user","isSelf":true}]}})");
	LAPILLI_CHECK(summary({text_event("@ボット メモリア きょうのこと", kGroup, mention)}, mf_default())
		== std::vector<std::string>{"mm|" + kGroup + "|1|-"});
	LAPILLI_CHECK(summary({text_event("ただいま")}, mf_default()) == std::vector<std::string>{"mf|" + kGroup + "|1|-"});
	LAPILLI_CHECK(summary({text_event("ただいま")}).empty());
	LAPILLI_CHECK(summary({text_event("ただいま", kOtherGroup)}, mf_default()).empty());
}

LAPILLI_TEST("routing: つなぐ は全サービスへ印付きで、トークごとに分けて同じ回し先はまとめる") {
	LAPILLI_CHECK(summary({text_event("つなぐ １２３４")}) == (std::vector<std::string>{"mf|" + kGroup + "|1|link", "mm|" + kGroup + "|1|link"}));
	LAPILLI_CHECK(summary({text_event("おてつだい 1"), text_event("メモリア"), text_event("おてつだい 2"), text_event("おてつだい", kOtherGroup)})
		== (std::vector<std::string>{"mf|" + kGroup + "|2|-", "mf|" + kOtherGroup + "|1|-", "mm|" + kGroup + "|1|-"}));
}

LAPILLI_TEST("routing: text 以外はふだんの相手へ、source の無いイベントは回さない、user / room で分ける") {
	Json image = Json::object();
	image["type"] = "message";
	image["source"] = {{"type", "group"}, {"groupId", kGroup}};
	image["message"] = {{"type", "image"}, {"id", "2"}};
	LAPILLI_CHECK(summary({image}, mf_default()) == std::vector<std::string>{"mf|" + kGroup + "|1|-"});
	LAPILLI_CHECK(summary({image}).empty());
	LAPILLI_CHECK(summary({obj(R"({"type":"message","message":{"type":"text","text":"おてつだい"}})")}).empty());
	Json direct = obj(R"({"type":"message","source":{"type":"user"},"message":{"type":"text","text":"おてつだい"}})");
	direct["source"]["userId"] = kUser;
	Json room = obj(R"({"type":"message","source":{"type":"room","roomId":"R0"},"message":{"type":"text","text":"メモリア"}})");
	room["source"]["userId"] = kUser;
	LAPILLI_CHECK(summary({direct, room}) == (std::vector<std::string>{"mf|" + kUser + "|1|-", "mm|R0|1|-"}));
}

LAPILLI_TEST("routing: postback は包みを外して包みのサービスへ。包みが無い・別チャネルのサービスは回さない") {
	const auto postback = [](const std::string& data) {
		Json event = Json::object();
		event["type"] = "postback";
		event["replyToken"] = "reply-token-2";
		event["source"] = {{"type", "group"}, {"groupId", kGroup}};
		event["postback"] = {{"data", data}};
		return event;
	};
	const auto deliveries = route_events({postback("cc:mm:action=done&id=1")}, kServices, no_links());
	LAPILLI_CHECK_EQ(deliveries.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(deliveries[0].service.name, std::string("mm"));
	LAPILLI_CHECK(deliveries[0].events[0]["postback"] == obj(R"({"data":"action=done&id=1"})"));
	LAPILLI_CHECK(summary({postback("action=done")}, mf_default()).empty());
	LAPILLI_CHECK(summary({postback("cc:other:action=done")}, mf_default()).empty());
}

LAPILLI_TEST("routing: 参加・退出のイベント") {
	const auto event = [](const std::string& type, const std::string& talk) {
		Json e = Json::object();
		e["type"] = type;
		e["source"] = {{"type", "group"}, {"groupId", talk}};
		return e;
	};
	for (const char* type : {"leave", "memberLeft", "memberJoined"}) {
		LAPILLI_CHECK(summary({event(type, kGroup)}, mf_default()) == (std::vector<std::string>{"mf|" + kGroup + "|1|-", "mm|" + kGroup + "|1|-"}));
		LAPILLI_CHECK(summary({event(type, kGroup)}).empty());
	}
	LAPILLI_CHECK_EQ(summary({event("join", kGroup)}).size(), std::size_t{2});
	Json follow = obj(R"({"type":"follow","source":{"type":"user"}})");
	follow["source"]["userId"] = kUser;
	LAPILLI_CHECK_EQ(summary({follow}).size(), std::size_t{2});
	const auto left = left_talks({event("leave", kGroup), event("memberLeft", kOtherGroup), event("leave", kGroup)});
	LAPILLI_CHECK(left == (std::vector<Talk>{{kGroup, "group"}}));
	//渡されたサービスの外へは回さない
	LAPILLI_CHECK(summary({text_event("つなぐ 1")}, no_links(), {kServiceMf}) == std::vector<std::string>{"mf|" + kGroup + "|1|link"});
}

// ---- replies

LAPILLI_TEST("replies: 返事の形を読む。形違いは nullopt、返事が無ければ空") {
	const auto replies = parse_service_replies(R"({"replies":[{"replyToken":"r1","messages":[{"type":"text","text":"a"}]}]})");
	LAPILLI_CHECK(replies.has_value() && replies->size() == 1);
	LAPILLI_CHECK_EQ((*replies)[0].reply_token, std::string("r1"));
	LAPILLI_CHECK(parse_service_replies(R"({"replies":[]})").has_value() && parse_service_replies(R"({"replies":[]})")->empty());
	//replies の無い本文・6 件の messages は形違い
	LAPILLI_CHECK(!parse_service_replies("{}").has_value());
	LAPILLI_CHECK(!parse_service_replies(R"({"replies":[{"replyToken":"r","messages":[{},{},{},{},{},{}]}]})").has_value());
	LAPILLI_CHECK(!parse_service_replies("not json").has_value());
	const auto answer = parse_service_answer(R"({"replies":[],"linked":true})");
	LAPILLI_CHECK(answer.has_value() && answer->linked && !answer->unlinked);
	LAPILLI_CHECK(!parse_service_answer(R"({"replies":[],"linked":"yes"})").has_value());
}

LAPILLI_TEST("replies: postback / datetimepicker の data を cc:<サービス>: で包み、uri はそのまま") {
	Reply reply;
	reply.reply_token = "reply-token-1";
	reply.messages.push_back(obj(R"({"type":"template","altText":"えらぶ","template":{"type":"buttons","text":"どれ","actions":[
		{"type":"postback","label":"できた","data":"action=done"},{"type":"uri","label":"ひらく","uri":"https://example.test/"}]},
		"quickReply":{"items":[{"type":"action","action":{"type":"datetimepicker","data":"pick=1","mode":"date"}}]}})"));
	const auto wrapped = wrap_reply_postbacks(reply, "mf");
	LAPILLI_CHECK(!wrapped.overflow);
	const auto& message = wrapped.reply.messages[0];
	LAPILLI_CHECK_EQ(message["template"]["actions"][0]["data"].get<std::string>(), std::string("cc:mf:action=done"));
	LAPILLI_CHECK(message["template"]["actions"][1] == obj(R"({"type":"uri","label":"ひらく","uri":"https://example.test/"})"));
	LAPILLI_CHECK_EQ(message["quickReply"]["items"][0]["action"]["data"].get<std::string>(), std::string("cc:mf:pick=1"));
	//元の返信は書き換えない
	LAPILLI_CHECK_EQ(reply.messages[0]["template"]["actions"][0]["data"].get<std::string>(), std::string("action=done"));
}

LAPILLI_TEST("replies: 包むと 300 文字を超える data があれば、その返信は元のまま") {
	const std::size_t limit = kMaxPostbackDataLength - std::string("cc:mf:").size();
	Reply fits;
	fits.reply_token = "r";
	fits.messages.push_back({{"type", "postback"}, {"data", std::string(limit, 'x')}});
	LAPILLI_CHECK_EQ(wrap_reply_postbacks(fits, "mf").reply.messages[0]["data"].get<std::string>().size(), kMaxPostbackDataLength);
	Reply over;
	over.reply_token = "r";
	over.messages.push_back({{"type", "postback"}, {"data", "short"}});
	over.messages.push_back({{"type", "postback"}, {"data", std::string(limit + 1, 'x')}});
	const auto wrapped = wrap_reply_postbacks(over, "mf");
	LAPILLI_CHECK(wrapped.overflow);
	LAPILLI_CHECK(wrapped.reply == over);
	Reply plain;
	plain.reply_token = "r";
	plain.messages.push_back(message_text("おかえり"));
	LAPILLI_CHECK(wrap_reply_postbacks(plain, "mf").reply == plain);
}

LAPILLI_TEST("replies: 包みを外す (元の data に : があってもよい)。包みが無ければ nullopt") {
	LAPILLI_CHECK(unwrap_postback_data(Json("cc:mf:action=done")) == std::optional<UnwrappedPostback>(UnwrappedPostback{"mf", "action=done"}));
	LAPILLI_CHECK(unwrap_postback_data(Json("cc:mm:a:b:c")) == std::optional<UnwrappedPostback>(UnwrappedPostback{"mm", "a:b:c"}));
	LAPILLI_CHECK(unwrap_postback_data(Json("cc:mf:")) == std::optional<UnwrappedPostback>(UnwrappedPostback{"mf", ""}));
	LAPILLI_CHECK(!unwrap_postback_data(Json("action=done")).has_value());
	LAPILLI_CHECK(!unwrap_postback_data(Json("cc:MF:x")).has_value());
	LAPILLI_CHECK(!unwrap_postback_data(Json()).has_value());
}

LAPILLI_TEST("replies: 同じ replyToken を設定順に連結し、5 件を超えた分は捨てて数える") {
	const auto merged = merge_replies({
		{Reply{"join-1", {message_text("mf です")}}},
		{Reply{"join-1", {message_text("mm です")}}, Reply{"other", {message_text("べつ")}}},
	});
	LAPILLI_CHECK(merged.replies == (std::vector<Reply>{Reply{"join-1", {message_text("mf です"), message_text("mm です")}}, Reply{"other", {message_text("べつ")}}}));
	LAPILLI_CHECK_EQ(merged.dropped, std::size_t{0});
	std::vector<Json> four, three;
	for (int i = 0; i < 4; ++i) four.push_back(message_text("mf-" + std::to_string(i)));
	for (int i = 0; i < 3; ++i) three.push_back(message_text("mm-" + std::to_string(i)));
	const auto capped = merge_replies({{Reply{"join-1", four}}, {Reply{"join-1", three}}});
	auto expected = four;
	expected.push_back(message_text("mm-0"));
	LAPILLI_CHECK((capped.replies == std::vector<Reply>{Reply{"join-1", expected}}));
	LAPILLI_CHECK_EQ(capped.dropped, std::size_t{2});
}

// ---- signature / relay headers

LAPILLI_TEST("signature: HMAC-SHA256 の base64 が一致するときだけ通す") {
	const std::string secret = "example-channel-secret";
	const std::string body = R"({"events":[]})";
	const auto signature = lapilli::crypto::base64_encode(lapilli::crypto::hmac_sha256(secret, body));
	LAPILLI_CHECK(verify_signature(secret, body, signature));
	LAPILLI_CHECK(!verify_signature(secret, body + " ", signature));
	LAPILLI_CHECK(!verify_signature("other", body, signature));
	LAPILLI_CHECK(!verify_signature(secret, body, std::nullopt));
	LAPILLI_CHECK(!verify_signature(secret, body, std::string()));
	LAPILLI_CHECK(!verify_signature("", body, signature));
	LAPILLI_CHECK(!verify_signature(secret, body, std::string("not base64!")));
}

LAPILLI_TEST("relay headers: 中継トークン・回し先・チャネル・長さと、指定があれば Host") {
	auto target = service("mf");
	target.host = "mf-hook.example.test";
	const auto headers = build_relay_headers(target, "relay-token", 12);
	LAPILLI_CHECK(lapilli::http::header_value(headers, "content-type") == std::optional<std::string>("application/json"));
	LAPILLI_CHECK(lapilli::http::header_value(headers, "authorization") == std::optional<std::string>("Bearer relay-token"));
	LAPILLI_CHECK(lapilli::http::header_value(headers, "x-concordia-line-target") == std::optional<std::string>("mf"));
	LAPILLI_CHECK(lapilli::http::header_value(headers, "x-concordia-line-channel") == std::optional<std::string>("ludiars"));
	LAPILLI_CHECK(lapilli::http::header_value(headers, "content-length") == std::optional<std::string>("12"));
	LAPILLI_CHECK(lapilli::http::header_value(headers, "host") == std::optional<std::string>("mf-hook.example.test"));
	LAPILLI_CHECK(!lapilli::http::header_value(build_relay_headers(service("mm"), "t", 0), "host").has_value());
	//LINE の署名は渡さない
	LAPILLI_CHECK(!lapilli::http::header_value(headers, "x-line-signature").has_value());
}

// ---- push

LAPILLI_TEST("push: requestId と text だけの messages (1〜3 件) を受け、形違いは nullopt") {
	LAPILLI_CHECK(parse_push_request(obj(R"({"requestId":"req-1","messages":[{"text":"おてつだい 1 つ"}]})"))
		== std::optional<PushBody>(PushBody{"req-1", {"おてつだい 1 つ"}}));
	Json max = Json::object();
	max["requestId"] = std::string(64, 'a');
	max["messages"] = Json::array({{{"text", "1"}}, {{"text", "2"}}, {{"text", std::string(1000, 'x')}}});
	LAPILLI_CHECK(parse_push_request(max).has_value());
	const auto ok = obj(R"({"requestId":"req-1","messages":[{"text":"a"}]})");
	const auto with = [&ok](const char* key, const Json& value) {
		auto copy = ok;
		copy[key] = value;
		return copy;
	};
	LAPILLI_CHECK(!parse_push_request(Json()).has_value());
	LAPILLI_CHECK(!parse_push_request(Json::array({ok})).has_value());
	LAPILLI_CHECK(!parse_push_request(with("messages", Json::array())).has_value());
	LAPILLI_CHECK(!parse_push_request(with("messages", obj(R"([{"text":"1"},{"text":"2"},{"text":"3"},{"text":"4"}])"))).has_value());
	LAPILLI_CHECK(!parse_push_request(with("messages", Json::array({{{"text", std::string(1001, 'x')}}}))).has_value());
	LAPILLI_CHECK(!parse_push_request(with("messages", obj(R"([{"text":"   "}])"))).has_value());
	LAPILLI_CHECK(!parse_push_request(with("messages", obj(R"([{"type":"text","text":"a"}])"))).has_value());
	LAPILLI_CHECK(!parse_push_request(with("messages", obj(R"(["a"])"))).has_value());
	LAPILLI_CHECK(!parse_push_request(with("requestId", Json(""))).has_value());
	LAPILLI_CHECK(!parse_push_request(with("requestId", Json(std::string(65, 'a')))).has_value());
	LAPILLI_CHECK(!parse_push_request(with("requestId", Json("req 1"))).has_value());
	LAPILLI_CHECK(!parse_push_request(with("requestId", Json(1))).has_value());
	LAPILLI_CHECK(!parse_push_request(with("to", Json("U0"))).has_value());
}

LAPILLI_TEST("push: Bearer のトークンのハッシュが一致するときだけ通す") {
	const std::string token = "example-push-token";
	const auto hash = hash_push_token(token);
	LAPILLI_CHECK_EQ(hash, lapilli::crypto::sha256_hex(token));
	LAPILLI_CHECK(match_push_token(hash, "Bearer " + token));
	LAPILLI_CHECK(!match_push_token(hash, std::string("Bearer other-token")));
	LAPILLI_CHECK(!match_push_token(hash, token));
	LAPILLI_CHECK(!match_push_token(hash, "Basic " + token));
	LAPILLI_CHECK(!match_push_token(hash, std::nullopt));
	LAPILLI_CHECK(!match_push_token(std::nullopt, "Bearer " + token));
	LAPILLI_CHECK(!match_push_token(std::string("not-a-hash"), "Bearer " + token));
}

LAPILLI_TEST("push: 発行は平文を返してハッシュだけを保存し、発行し直すと前のトークンは通らない") {
	MemorySettings store;
	const auto first = issue_push_token(store, "mf");
	LAPILLI_CHECK(read_push_token_hash(store, "mf") == std::optional<std::string>(hash_push_token(first)));
	for (const auto& [key, value] : store.rows) LAPILLI_CHECK(value != first);
	const auto second = issue_push_token(store, "mf");
	LAPILLI_CHECK(second != first);
	LAPILLI_CHECK(!match_push_token(read_push_token_hash(store, "mf"), "Bearer " + first));
	LAPILLI_CHECK(match_push_token(read_push_token_hash(store, "mf"), "Bearer " + second));
	store.remove(service_key("mf", "push_token_sha256"));
	LAPILLI_CHECK(!read_push_token_hash(store, "mf").has_value());
}

LAPILLI_TEST("push: pushEnabled は既定で無効、切り替えられる。復号できない値は未設定扱い") {
	MemorySettings store;
	LAPILLI_CHECK(!read_push_enabled(store, "mf"));
	write_push_enabled(store, "mf", true);
	LAPILLI_CHECK(read_push_enabled(store, "mf"));
	LAPILLI_CHECK(store.rows.at("line_webhook.service.mf.push_enabled") == "true");
	write_push_enabled(store, "mf", false);
	LAPILLI_CHECK(!read_push_enabled(store, "mf"));
	LAPILLI_CHECK(store.rows.count("line_webhook.service.mf.push_enabled") == 0);
	write_push_enabled(store, "mf", true);
	issue_push_token(store, "mf");
	store.broken = true;
	LAPILLI_CHECK(!read_push_token_hash(store, "mf").has_value());
	LAPILLI_CHECK(!read_push_enabled(store, "mf"));
}

LAPILLI_TEST("push: 秘密値のキーは TS 版と同じ") {
	LAPILLI_CHECK_EQ(channel_secret_key("ludiars", "channel_secret"), std::string("line_webhook.channel.ludiars.channel_secret"));
	LAPILLI_CHECK_EQ(channel_secret_key("ludiars", "channel_access_token"), std::string("line_webhook.channel.ludiars.channel_access_token"));
	LAPILLI_CHECK_EQ(service_key("mf", "relay_token"), std::string("line_webhook.service.mf.relay_token"));
	bool threw = false;
	try {
		channel_secret_key("Bad", "channel_secret");
	} catch (const std::invalid_argument&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
}

LAPILLI_TEST("push: そのチャネルでそのサービスがふだんの相手のトークだけを重複なく返す") {
	const std::vector<PushTalkRow> links = {
		{"ludiars", "C1", "mf", true}, {"ludiars", "C2", "mf", false}, {"ludiars", "C3", "mm", true},
		{"other", "C4", "mf", true}, {"ludiars", "U5", "mf", true}, {"ludiars", "C1", "mf", true},
	};
	LAPILLI_CHECK(select_push_talks(links, "ludiars", "mf") == (std::vector<std::string>{"C1", "U5"}));
	LAPILLI_CHECK(select_push_talks(links, "ludiars", "none").empty());
}

LAPILLI_TEST("push: Retry-Key は UUID v5 の形で、同じ 4 つ組なら同じ") {
	const auto key = derive_push_retry_key("ludiars", "mf", "req-1", "C1");
	LAPILLI_CHECK(std::regex_match(key, std::regex("^[0-9a-f]{8}-[0-9a-f]{4}-5[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$")));
	LAPILLI_CHECK_EQ(derive_push_retry_key("ludiars", "mf", "req-1", "C1"), key);
	LAPILLI_CHECK(derive_push_retry_key("ludiars", "mf", "req-1", "C2") != key);
	LAPILLI_CHECK(derive_push_retry_key("ludiars", "mf", "req-2", "C1") != key);
	LAPILLI_CHECK(derive_push_retry_key("ludiars", "mm", "req-1", "C1") != key);
	LAPILLI_CHECK(derive_push_retry_key("other", "mf", "req-1", "C1") != key);
}

LAPILLI_TEST("push: 1 分 10 件まで。1 分経てば枠が戻る") {
	std::vector<std::int64_t> history;
	for (std::size_t i = 0; i < kPushRateLimit; ++i) {
		const auto slot = take_push_slot(history, 1000 + static_cast<std::int64_t>(i));
		LAPILLI_CHECK(slot.allowed);
		history = slot.history;
	}
	LAPILLI_CHECK(take_push_slot(history, 2000) == (PushSlot{false, history}));
	const auto later = take_push_slot(history, 1000 + kPushRateWindowMs);
	LAPILLI_CHECK(later.allowed);
	LAPILLI_CHECK_EQ(later.history.size(), kPushRateLimit);
}

LAPILLI_TEST("push: 枠はサービスごと、requestId の結果は 24 時間覚える") {
	PushLedger ledger;
	for (std::size_t i = 0; i < kPushRateLimit; ++i) LAPILLI_CHECK(ledger.take("mf", 0));
	LAPILLI_CHECK(!ledger.take("mf", 0));
	LAPILLI_CHECK(ledger.take("mm", 0));
	std::promise<PushResult> promise;
	promise.set_value(PushResult{1, 0});
	ledger.remember("k", 0, promise.get_future().share());
	const auto recalled = ledger.recall("k", kPushRequestMemoMs - 1);
	LAPILLI_CHECK(recalled.has_value() && recalled->get() == (PushResult{1, 0}));
	LAPILLI_CHECK(!ledger.recall("k", kPushRequestMemoMs).has_value());
}

LAPILLI_TEST("push: begin は記憶 → チャネルアクセストークン → 送信枠の順で決める") {
	PushLedger ledger;
	LAPILLI_CHECK(ledger.begin("a", "mf", 0, false).kind == PushLedger::Kind::NotConfigured);
	const auto fresh = ledger.begin("a", "mf", 0, true);
	LAPILLI_CHECK(fresh.kind == PushLedger::Kind::Fresh);
	//送信中でも同じ requestId は同じ結果を待つ
	const auto replay = ledger.begin("a", "mf", 1, false);
	LAPILLI_CHECK(replay.kind == PushLedger::Kind::Replay);
	fresh.promise->set_value(PushResult{2, 1});
	LAPILLI_CHECK(replay.previous.get() == (PushResult{2, 1}));
	for (std::size_t i = 1; i < kPushRateLimit; ++i) LAPILLI_CHECK(ledger.begin("n" + std::to_string(i), "mf", 0, true).kind == PushLedger::Kind::Fresh);
	LAPILLI_CHECK(ledger.begin("over", "mf", 0, true).kind == PushLedger::Kind::RateLimited);
}

// ---- LINE の API

LAPILLI_TEST("line api: push は Retry-Key 付きで text を送り、409 は送れている扱い・429 は失敗") {
	std::vector<lapilli::http::ClientRequest> calls;
	int status = 200;
	const auto send = make_push_sender("http://line.example.test", [&](const lapilli::http::ClientRequest& request) {
		calls.push_back(request);
		lapilli::http::ClientResponse response;
		response.status = status;
		response.body = "{}";
		return response;
	});
	const PushRequest request{"example-access-token", "C1", {"a", "b"}, "k-1"};
	LAPILLI_CHECK(send(request).ok);
	LAPILLI_CHECK_EQ(calls[0].url, std::string("http://line.example.test/v2/bot/message/push"));
	LAPILLI_CHECK(lapilli::http::header_value(calls[0].headers, "authorization") == std::optional<std::string>("Bearer example-access-token"));
	LAPILLI_CHECK(lapilli::http::header_value(calls[0].headers, "x-line-retry-key") == std::optional<std::string>("k-1"));
	LAPILLI_CHECK(lapilli::json::parse(calls[0].body) == obj(R"({"to":"C1","messages":[{"type":"text","text":"a"},{"type":"text","text":"b"}]})"));
	status = 409;
	LAPILLI_CHECK(send(request).ok);
	status = 429;
	const auto limited = send(request);
	LAPILLI_CHECK(!limited.ok && limited.status == std::optional<int>(429));
	LAPILLI_CHECK_EQ(calls.size(), std::size_t{3});
	const auto failing = make_push_sender("http://line.example.test", [](const lapilli::http::ClientRequest&) -> lapilli::http::ClientResponse {
		throw std::runtime_error("offline");
	});
	const auto offline = failing(request);
	LAPILLI_CHECK(!offline.ok && !offline.status.has_value());
}

LAPILLI_TEST("line api: reply は replyToken と messages を送る") {
	std::vector<lapilli::http::ClientRequest> calls;
	const auto send = make_reply_sender("http://line.example.test", [&](const lapilli::http::ClientRequest& request) {
		calls.push_back(request);
		lapilli::http::ClientResponse response;
		response.status = 200;
		return response;
	});
	LAPILLI_CHECK(send(ReplyRequest{"tok", Reply{"r1", {message_text("おかえり")}}}).ok);
	LAPILLI_CHECK_EQ(calls[0].url, std::string("http://line.example.test/v2/bot/message/reply"));
	LAPILLI_CHECK(lapilli::json::parse(calls[0].body) == obj(R"({"replyToken":"r1","messages":[{"type":"text","text":"おかえり"}]})"));
}
