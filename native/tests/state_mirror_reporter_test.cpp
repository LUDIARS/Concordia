// Domain: state-mirror
// 送る側と受ける側を、偽の Revisor と、途中で落とせる口でつなぐ (spec/feature/state-mirror.md 第 4 章)。
#include "state_mirror_support.hpp"

#include <algorithm>
#include <utility>
#include <vector>

using namespace concordia;
using namespace concordia::test;
using state_mirror::ReportStep;

namespace {

//Revisor の spec/interface/local-pr.md の state.wait と local-pr.list のとおりに答える。待たない
struct FakeRevisor {
	std::vector<Json> records;
	std::string epoch = "r1";
	std::int64_t position = 1;
	std::int64_t rules_position = 1;
	bool away = false;
	int lists = 0;
	std::function<void()> while_listing;

	Json& find(const std::string& id) {
		return *std::ranges::find_if(records, [&](const Json& each) { return each.at("id") == Json(id); });
	}
	std::expected<Json, std::string> answer(std::uint16_t operation, const Json& params) {
		if (away) return std::unexpected("away");
		if (operation == state_mirror::kRevisorStateWait) {
			const auto known = params.contains("epoch") && params.at("epoch") == Json(epoch) && params.at("position").get<std::int64_t>() <= position;
			return Json{{"epoch", epoch}, {"position", position}, {"resync", !known || params.at("position").get<std::int64_t>() < rules_position}};
		}
		++lists;
		if (while_listing) std::exchange(while_listing, {})();
		//新しい順。2 件ずつ
		std::vector<Json> found;
		for (const auto& each : records) {
			if (params.contains("state") && each.at("status") != params.at("state")) continue;
			if (params.contains("updatedAfter") && each.at("updatedAt").get<std::string>() <= params.at("updatedAfter").get<std::string>()) continue;
			found.push_back(each);
		}
		const auto from = params.contains("cursor") ? static_cast<std::size_t>(std::stoul(params.at("cursor").get<std::string>())) : std::size_t{0};
		Json out{{"items", Json::array()}};
		for (auto i = from; i < std::min(found.size(), from + 2); ++i) out["items"].push_back(found[i]);
		if (from + 2 < found.size()) out["next"] = std::to_string(from + 2);
		return out;
	}
};

struct Joined {
	MirrorWorld world;
	FakeRevisor revisor;
	std::vector<std::string> sent;
	bool lose_request = false;
	bool lose_answer = false;
	int epochs = 0;
	std::unique_ptr<state_mirror::RevisorReporter> reporter;

	Joined() {
		for (const char* id : {"a", "b", "c"}) revisor.records.push_back(pr_record(id, "queued", kMirrorStart));
		restart_worker();
	}
	void restart_worker() {
		reporter = std::make_unique<state_mirror::RevisorReporter>(state_mirror::RevisorReporter::Identity{kOffice.environment_id, kOffice.worker_id, kOffice.generation},
			state_mirror::RevisorReporter::Ports{[this](std::uint16_t operation, const Json& params) { return revisor.answer(operation, params); },
				[this](const std::string& body) -> std::expected<Json, std::string> {
					if (lose_request) return std::unexpected("away");
					sent.push_back(body);
					auto out = world.mirror->receive(kOffice, body);
					if (lose_answer) return std::unexpected("cut");
					return out;
				},
				[this] { return world.now; }, [this] { return "e" + std::to_string(++epochs); }});
	}
	void write(const std::string& id, const std::string& check) {
		world.now += 10;
		revisor.find(id)["checkStatus"] = check;
		revisor.find(id)["updatedAt"] = shared::format_iso_ms(world.now);
		++revisor.position;
	}
	ReportStep step() { return reporter->step(); }
	//管制の写しが、今の正本と同じか
	bool same() {
		std::map<std::string, std::string> want;
		for (const auto& each : revisor.records) want["local-pr/" + each.at("id").get<std::string>()] = each.at("checkStatus").get<std::string>();
		return world.shown() == want && world.stream().at("collection") == Json("current");
	}
	Json last() const { return Json::parse(sent.back()); }
};

} // namespace

LAPILLI_TEST("初めは全部、次からは変わった物だけを送る") {
	Joined joined;
	LAPILLI_CHECK(joined.step() == ReportStep::Sent);
	LAPILLI_CHECK(joined.same());
	LAPILLI_CHECK(joined.step() == ReportStep::Quiet);
	joined.write("b", "running");
	LAPILLI_CHECK(joined.step() == ReportStep::Sent);
	LAPILLI_CHECK_EQ(joined.last().at("kind"), Json("change"));
	LAPILLI_CHECK_EQ(joined.last().at("items").size(), std::size_t{1});
	LAPILLI_CHECK(joined.same());
	//変わらなくても、30 秒ごとに確かめたと送る
	joined.world.now += 30'000;
	LAPILLI_CHECK(joined.step() == ReportStep::Sent);
	LAPILLI_CHECK_EQ(joined.last().at("kind"), Json("confirmed"));
	LAPILLI_CHECK_EQ(joined.world.stream().at("observedAt"), Json(shared::format_iso_ms(joined.world.now)));
}

LAPILLI_TEST("要求か答えが落ちても、同じ物を送り直して続く。番号は飛ばない") {
	Joined joined;
	(void)joined.step();
	joined.write("a", "running");
	joined.lose_request = true;
	LAPILLI_CHECK(joined.step() == ReportStep::ControlAway);
	joined.write("b", "running");	//届かない間の変化
	LAPILLI_CHECK(joined.step() == ReportStep::ControlAway);
	joined.lose_request = false;
	joined.lose_answer = true;
	LAPILLI_CHECK(joined.step() == ReportStep::ControlAway);	//管制は受けたが、子は知らない
	joined.lose_answer = false;
	LAPILLI_CHECK(joined.step() == ReportStep::Sent);
	LAPILLI_CHECK_EQ(joined.sent.at(joined.sent.size() - 1), joined.sent.at(joined.sent.size() - 2));
	LAPILLI_CHECK(joined.step() == ReportStep::Sent);
	LAPILLI_CHECK(joined.same());
	LAPILLI_CHECK_EQ(joined.epochs, 1);
}

LAPILLI_TEST("管制が前の DB に戻っても、取り直しで正本と同じになる") {
	Joined joined;
	(void)joined.step();
	joined.write("a", "running");
	(void)joined.step();
	MirrorWorld other;	//番号を知らない管制
	std::swap(joined.world.files.dir, other.files.dir);
	joined.world.restart();
	joined.write("b", "test_ok");
	LAPILLI_CHECK(joined.step() == ReportStep::Resync);
	LAPILLI_CHECK(joined.step() == ReportStep::Sent);
	LAPILLI_CHECK(joined.same());
}

LAPILLI_TEST("子の起動し直し、Revisor の起動し直し、決まりの変更は、全部を読み直す") {
	Joined joined;
	(void)joined.step();
	joined.write("a", "running");
	joined.restart_worker();
	LAPILLI_CHECK(joined.step() == ReportStep::Sent);
	LAPILLI_CHECK(joined.same());

	joined.revisor.epoch = "r2";
	joined.revisor.position = 1;
	joined.revisor.find("c")["checkStatus"] = "failed";
	LAPILLI_CHECK(joined.step() == ReportStep::Sent);
	LAPILLI_CHECK_EQ(joined.last().at("kind"), Json("snapshot"));
	LAPILLI_CHECK(joined.same());

	//検査の定義が変わる: どの PR も書かれていない
	for (auto& each : joined.revisor.records) each["basisInForce"]["testDefinitionVersion"] = "t2";
	joined.revisor.rules_position = ++joined.revisor.position;
	LAPILLI_CHECK(joined.step() == ReportStep::Sent);
	const auto stream = joined.world.stream();
	for (const auto& item : stream.at("items")) LAPILLI_CHECK_EQ(item.at("body").at("basisInForce").at("testDefinitionVersion"), Json("t2"));
}

LAPILLI_TEST("読んでいる間の変化を落とさない") {
	Joined joined;
	joined.revisor.while_listing = [&] { joined.write("a", "running"); };
	(void)joined.step();
	(void)joined.step();
	LAPILLI_CHECK(joined.same());
	//同じ時刻に 2 つ変わり、片方だけが見えていた場合
	joined.write("b", "running");
	(void)joined.step();
	joined.revisor.find("c")["checkStatus"] = "running";
	joined.revisor.find("c")["updatedAt"] = joined.revisor.find("b").at("updatedAt");
	++joined.revisor.position;
	(void)joined.step();
	LAPILLI_CHECK(joined.same());
}

LAPILLI_TEST("Revisor が止まれば、子とつながったままでも古くなる") {
	Joined joined;
	(void)joined.step();
	joined.revisor.away = true;
	const auto before = joined.sent.size();
	for (int i = 0; i < 4; ++i) {
		joined.world.now += 30'000;
		LAPILLI_CHECK(joined.step() == ReportStep::SourceAway);
	}
	LAPILLI_CHECK_EQ(joined.sent.size(), before);
	LAPILLI_CHECK_EQ(joined.world.stream().at("stale"), Json(true));
	joined.revisor.away = false;
	LAPILLI_CHECK(joined.step() == ReportStep::Sent);
	LAPILLI_CHECK_EQ(joined.world.stream().at("stale"), Json(false));
}

LAPILLI_TEST("消えた PR は、1 時間ごとの全部の読み直しで消える") {
	Joined joined;
	(void)joined.step();
	joined.revisor.records.pop_back();
	++joined.revisor.position;
	(void)joined.step();
	LAPILLI_CHECK_EQ(joined.world.shown().size(), std::size_t{3});
	joined.world.now += 60LL * 60 * 1000;
	LAPILLI_CHECK(joined.step() == ReportStep::Sent);
	LAPILLI_CHECK(joined.same());
}

LAPILLI_TEST("決めた項目だけを送る。鍵の形の題は伏せ、形の合わない 1 件は数で伝える") {
	Joined joined;
	const std::string key = "ghp_a1b2c3d4e5f6a7b8c9d0";
	joined.revisor.find("a")["title"] = "鍵は " + key;
	joined.revisor.find("b")["title"] = "改行\nのある題";
	joined.revisor.find("c")["checkStatus"] = "見たことのない語";
	LAPILLI_CHECK(joined.step() == ReportStep::Sent);
	const auto stream = joined.world.stream();
	LAPILLI_CHECK_EQ(stream.at("unreadable"), Json(1));
	LAPILLI_CHECK_EQ(stream.at("items").size(), std::size_t{2});
	const auto body = stream.at("items").at(0).at("body");
	LAPILLI_CHECK(body.at("title").is_null());
	LAPILLI_CHECK_EQ(stream.at("items").at(1).at("body").at("title"), Json("改行 のある題"));
	LAPILLI_CHECK_EQ(body.at("tests"), Json::array({Json{{"name", "unit"}, {"status", "passed"}, {"durationMs", 12}}}));
	LAPILLI_CHECK_EQ(body.at("stages"), Json::array({"tests"}));
	LAPILLI_CHECK_EQ(body.at("decision").at("riskScore"), Json("12.5"));
	for (const auto& each : joined.sent) {
		for (const auto& hidden : {key, std::string("本文"), std::string("出力"), std::string("落ちた")}) LAPILLI_CHECK(!each.contains(hidden));
	}
}

LAPILLI_TEST("多ければ分けて送り、全部がそろってから入れ替わる") {
	Joined joined;
	joined.revisor.records.clear();
	for (int i = 0; i < 250; ++i) joined.revisor.records.push_back(pr_record("p" + std::to_string(i), "queued", kMirrorStart));
	joined.lose_request = true;
	LAPILLI_CHECK(joined.step() == ReportStep::ControlAway);
	joined.lose_request = false;
	LAPILLI_CHECK(joined.step() == ReportStep::Sent);
	LAPILLI_CHECK_EQ(joined.sent.size(), std::size_t{3});
	LAPILLI_CHECK(joined.same());
}
