// Domain: service-hub
// hub-status v1 の型の検査 (受入条件 1)
#include "hub/hub_status.hpp"
#include "hub_fixture.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::hub;
using concordia::test::sample_status;
using lapilli::Json;

namespace {

std::string fail_path(const Json& value) {
	const auto result = validate_hub_status(value);
	if (const auto* error = std::get_if<ValidationError>(&result)) return error->path.empty() ? "<root>" : error->path;
	return "<ok>";
}

} // namespace

LAPILLI_TEST("設計の例は型に合い、知らない項目は無視する") {
	const auto result = validate_hub_status(sample_status());
	const auto* status = std::get_if<HubStatus>(&result);
	LAPILLI_CHECK(status != nullptr);
	LAPILLI_CHECK_EQ(status->service.code, std::string("actio"));
	LAPILLI_CHECK(status->state == ServiceState::ok);
	LAPILLI_CHECK_EQ(status->metrics.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(status->metrics[0].value.value_or(-1), std::int64_t{12});
	LAPILLI_CHECK_EQ(status->attention.size(), std::size_t{1});
	LAPILLI_CHECK(status->attention[0].kind == AttentionKind::human_judgment);
	LAPILLI_CHECK(!status->attention[0].owner.has_value());
	LAPILLI_CHECK_EQ(status->observed_at_ms, concordia::test::kObservedMs);
	LAPILLI_CHECK_EQ(status->ui_link.value_or(""), std::string("https://example.test/"));
}

LAPILLI_TEST("必須の項目が欠けると合わない") {
	for (const char* key : {"schema", "service", "observedAt", "state", "summary", "metrics", "attention"}) {
		Json value = sample_status();
		value.erase(key);
		LAPILLI_CHECK_EQ(fail_path(value), std::string(key));
	}
	Json no_code = sample_status();
	no_code["service"].erase("code");
	LAPILLI_CHECK_EQ(fail_path(no_code), std::string("service.code"));
	Json no_owner = sample_status();
	no_owner["attention"][0].erase("owner");
	LAPILLI_CHECK_EQ(fail_path(no_owner), std::string("attention[0].owner"));
}

LAPILLI_TEST("任意の項目はなくてよい") {
	Json value = sample_status();
	value["service"].erase("version");
	value["service"].erase("revision");
	value.erase("links");
	value["attention"][0].erase("link");
	value["metrics"][0].erase("unit");
	LAPILLI_CHECK_EQ(fail_path(value), std::string("<ok>"));
}

LAPILLI_TEST("版・state・kind の値を照らす") {
	Json schema = sample_status();
	schema["schema"] = "ludiars.hub-status/v2";
	LAPILLI_CHECK_EQ(fail_path(schema), std::string("schema"));
	Json state = sample_status();
	state["state"] = "unreachable";
	LAPILLI_CHECK_EQ(fail_path(state), std::string("state"));
	Json kind = sample_status();
	kind["attention"][0]["kind"] = "question";
	LAPILLI_CHECK_EQ(fail_path(kind), std::string("attention[0].kind"));
}

LAPILLI_TEST("summary は 200 文字まで (文字で数える)") {
	Json value = sample_status();
	std::string text;
	for (int i = 0; i < 200; ++i) text += "あ";
	value["summary"] = text;
	LAPILLI_CHECK_EQ(fail_path(value), std::string("<ok>"));
	value["summary"] = text + "あ";
	LAPILLI_CHECK_EQ(fail_path(value), std::string("summary"));
}

LAPILLI_TEST("metrics は 20 件、attention は 50 件まで") {
	Json metrics = sample_status();
	metrics["metrics"] = Json::array();
	for (int i = 0; i < 21; ++i) metrics["metrics"].push_back({{"key", "a.b" + std::to_string(i)}, {"label", "x"}, {"value", 1}});
	LAPILLI_CHECK_EQ(fail_path(metrics), std::string("metrics"));
	metrics["metrics"].erase(20);
	LAPILLI_CHECK_EQ(fail_path(metrics), std::string("<ok>"));

	Json attention = sample_status();
	Json item = attention["attention"][0];
	attention["attention"] = Json::array();
	for (int i = 0; i < 51; ++i) {
		item["id"] = "a" + std::to_string(i);
		attention["attention"].push_back(item);
	}
	LAPILLI_CHECK_EQ(fail_path(attention), std::string("attention"));
}

LAPILLI_TEST("metric の key は小文字の <対象>.<状態>、value は 0 以上の整数か null") {
	for (const char* bad : {"Tasks.pending", "tasks", "tasks.", ".pending", "tasks..pending", "tasks.pend-ing"}) {
		Json value = sample_status();
		value["metrics"][0]["key"] = bad;
		LAPILLI_CHECK_EQ(fail_path(value), std::string("metrics[0].key"));
	}
	Json ok = sample_status();
	ok["metrics"][0]["key"] = "nexus.runs_waiting.total";
	ok["metrics"][0]["value"] = nullptr;
	LAPILLI_CHECK_EQ(fail_path(ok), std::string("<ok>"));
	for (const Json& bad : {Json(-1), Json(1.5), Json("12"), Json(true)}) {
		Json value = sample_status();
		value["metrics"][0]["value"] = bad;
		LAPILLI_CHECK_EQ(fail_path(value), std::string("metrics[0].value"));
	}
	Json whole = sample_status();
	whole["metrics"][0]["value"] = 12.0;
	LAPILLI_CHECK_EQ(fail_path(whole), std::string("<ok>"));
}

LAPILLI_TEST("時刻は時差つきの ISO 8601、リンクは http(s)") {
	Json observed = sample_status();
	observed["observedAt"] = "2026-12-14 09:00";
	LAPILLI_CHECK_EQ(fail_path(observed), std::string("observedAt"));
	Json since = sample_status();
	since["attention"][0]["since"] = "yesterday";
	LAPILLI_CHECK_EQ(fail_path(since), std::string("attention[0].since"));
	Json link = sample_status();
	link["attention"][0]["link"] = "javascript:alert(1)";
	LAPILLI_CHECK_EQ(fail_path(link), std::string("attention[0].link"));
	Json ui = sample_status();
	ui["links"]["ui"] = "file:///etc/passwd";
	LAPILLI_CHECK_EQ(fail_path(ui), std::string("links.ui"));
}

LAPILLI_TEST("同じ応答の中で attention の id が重なると合わない") {
	Json value = sample_status();
	value["attention"].push_back(value["attention"][0]);
	LAPILLI_CHECK_EQ(fail_path(value), std::string("attention[1].id"));
}

LAPILLI_TEST("本体は 64 KiB まで、JSON でなければ合わない") {
	LAPILLI_CHECK(std::holds_alternative<ValidationError>(parse_hub_status("not json")));
	LAPILLI_CHECK(std::holds_alternative<ValidationError>(parse_hub_status(std::string(64 * 1024 + 1, ' '))));
	LAPILLI_CHECK(std::holds_alternative<HubStatus>(parse_hub_status(lapilli::json::stringify(sample_status()))));
}
