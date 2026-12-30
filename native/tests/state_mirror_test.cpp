// Domain: state-mirror
// 受ける側: 番号の続き・重複・欠番・食い違い・取り直し・鮮度・身元 (spec/feature/state-mirror.md 第 3・5 章)。
#include "state_mirror_support.hpp"

using namespace concordia;
using namespace concordia::test;

namespace {

using Shown = std::map<std::string, std::string>;

Json items(std::initializer_list<Json> each) { return Json(Json::array_t(each)); }
Json opened(MirrorWorld& world, const std::string& epoch = "e1") {
	return world.send(envelope(epoch, 1, "snapshot", world.now, items({pr_item("a", "queued"), pr_item("b", "running")})));
}

} // namespace

LAPILLI_TEST("全部を受けてから変化を当てる。頭が取り直しでなければ受けない") {
	MirrorWorld world;
	const auto early = world.send(envelope("e1", 1, "change", world.now, items({pr_item("a", "queued")})));
	LAPILLI_CHECK_EQ(early, (Json{{"accepted", false}, {"sequence", 0}, {"resync", true}, {"reason", "unknown_epoch"}}));
	LAPILLI_CHECK(world.mirror->view().empty());

	LAPILLI_CHECK_EQ(opened(world), (Json{{"accepted", true}, {"sequence", 1}, {"resync", false}}));
	LAPILLI_CHECK_EQ(world.stream().at("collection"), Json("current"));
	LAPILLI_CHECK_EQ(world.send(envelope("e1", 2, "change", world.now, items({pr_item("b", "test_ok", kMirrorStart + 1)}))).at("sequence"), Json(2));
	LAPILLI_CHECK(world.shown() == (Shown{{"local-pr/a", "queued"}, {"local-pr/b", "test_ok"}}));
}

LAPILLI_TEST("1・2・2・4・3 と来たら、4 は当てずに取り直しを頼み、済めば正本と同じになる") {
	MirrorWorld world;
	(void)opened(world);
	const auto second = envelope("e1", 2, "change", world.now, items({pr_item("a", "running", kMirrorStart + 1)}));
	LAPILLI_CHECK_EQ(world.send(second), (Json{{"accepted", true}, {"sequence", 2}, {"resync", false}}));
	LAPILLI_CHECK_EQ(world.send(second), (Json{{"accepted", true}, {"sequence", 2}, {"resync", false}}));

	world.now += 1000;
	const auto fourth = world.send(envelope("e1", 4, "change", world.now, items({pr_item("a", "failed", kMirrorStart + 3)})));
	LAPILLI_CHECK_EQ(fourth, (Json{{"accepted", false}, {"sequence", 2}, {"resync", true}, {"reason", "gap"}}));
	LAPILLI_CHECK_EQ(world.shown().at("local-pr/a"), std::string("running"));
	LAPILLI_CHECK_EQ(world.stream().at("collection"), Json("syncing"));

	//遅れて来た 3 は当ててよいが、4 が抜けているので、そろったとは言わない。確かめたとも言わない
	const auto third = world.send(envelope("e1", 3, "change", world.now, items({pr_item("a", "action_required", kMirrorStart + 2)})));
	LAPILLI_CHECK_EQ(third, (Json{{"accepted", true}, {"sequence", 3}, {"resync", true}}));
	LAPILLI_CHECK_EQ(world.stream().at("collection"), Json("syncing"));
	LAPILLI_CHECK_EQ(world.stream().at("observedAt"), Json(shared::format_iso_ms(kMirrorStart)));

	LAPILLI_CHECK_EQ(world.send(envelope("e2", 1, "snapshot", world.now, items({pr_item("a", "failed", kMirrorStart + 3)}))).at("accepted"), Json(true));
	LAPILLI_CHECK_EQ(world.stream().at("collection"), Json("current"));
	LAPILLI_CHECK(world.shown() == (Shown{{"local-pr/a", "failed"}}));	//b は正本から消えていた
}

LAPILLI_TEST("同じ番号で中身が違えば上書きせず、取り直しが済むまで食い違いのまま") {
	MirrorWorld world;
	(void)opened(world);
	(void)world.send(envelope("e1", 2, "change", world.now, items({pr_item("a", "running", kMirrorStart + 1)})));
	const auto other = world.send(envelope("e1", 2, "change", world.now, items({pr_item("a", "test_ok", kMirrorStart + 1)})));
	LAPILLI_CHECK_EQ(other.at("reason"), Json("conflict"));
	LAPILLI_CHECK_EQ(world.shown().at("local-pr/a"), std::string("running"));
	LAPILLI_CHECK_EQ(world.stream().at("collection"), Json("conflict"));
	auto first = envelope("e2", 1, "snapshot", world.now, items({pr_item("a", "test_ok", kMirrorStart + 1)}));
	first["last"] = false;
	LAPILLI_CHECK_EQ(world.send(first), (Json{{"accepted", true}, {"sequence", 1}, {"resync", false}}));
	LAPILLI_CHECK_EQ(world.stream().at("collection"), Json("conflict"));
	auto last = envelope("e2", 2, "snapshot", world.now, Json::array());
	last["part"] = 2;
	(void)world.send(last);
	LAPILLI_CHECK_EQ(world.stream().at("collection"), Json("current"));
	LAPILLI_CHECK(world.shown() == (Shown{{"local-pr/a", "test_ok"}}));
}

LAPILLI_TEST("取り直しの途中で切れたら、前の写しのまま。次の取り直しに混ざらない") {
	MirrorWorld world;
	(void)opened(world);
	auto half = envelope("e2", 1, "snapshot", world.now, items({pr_item("c", "queued")}));
	half["last"] = false;
	(void)world.send(half);
	LAPILLI_CHECK_EQ(world.stream().at("collection"), Json("syncing"));
	LAPILLI_CHECK_EQ(world.shown().size(), std::size_t{2});
	//途中で変化が来たら、続けられない
	LAPILLI_CHECK_EQ(world.send(envelope("e2", 2, "change", world.now, items({pr_item("c", "running")}))).at("reason"), Json("broken_snapshot"));
	(void)world.send(envelope("e3", 1, "snapshot", world.now, items({pr_item("d", "queued")})));
	LAPILLI_CHECK(world.shown() == (Shown{{"local-pr/d", "queued"}}));
}

LAPILLI_TEST("子と管制の起動し直し: 前の番号の物は、今を巻き戻さない") {
	MirrorWorld world;
	(void)opened(world);
	(void)world.send(envelope("e2", 1, "snapshot", world.now, items({pr_item("a", "test_ok", kMirrorStart + 5)})));
	const auto late = world.send(envelope("e1", 2, "change", world.now, items({pr_item("a", "running", kMirrorStart + 9)})));
	LAPILLI_CHECK_EQ(late, (Json{{"accepted", false}, {"sequence", 1}, {"resync", false}, {"reason", "old_epoch"}}));
	LAPILLI_CHECK_EQ(opened(world).at("reason"), Json("old_epoch"));

	world.restart();
	LAPILLI_CHECK(world.shown() == (Shown{{"local-pr/a", "test_ok"}}));
	LAPILLI_CHECK_EQ(world.send(envelope("e2", 2, "confirmed", world.now)), (Json{{"accepted", true}, {"sequence", 2}, {"resync", false}}));
}

LAPILLI_TEST("版の古い 1 件だけを捨てる。同じ版は当てる") {
	MirrorWorld world;
	(void)world.send(envelope("e1", 1, "snapshot", world.now, items({pr_item("a", "test_ok", kMirrorStart + 5), pr_item("b", "queued", kMirrorStart)})));
	(void)world.send(envelope("e1", 2, "change", world.now, items({pr_item("a", "queued", kMirrorStart + 4), pr_item("b", "running", kMirrorStart)})));
	LAPILLI_CHECK(world.shown() == (Shown{{"local-pr/a", "test_ok"}, {"local-pr/b", "running"}}));
	Json gone{{"subject", "local-pr/a"}, {"revision", shared::format_iso_ms(kMirrorStart + 6)}, {"removed", true}};
	(void)world.send(envelope("e1", 3, "change", world.now, items({gone})));
	LAPILLI_CHECK_EQ(world.shown().size(), std::size_t{1});
}

LAPILLI_TEST("鮮度は、正本に確かめた時刻だけで延びる") {
	MirrorWorld world;
	(void)opened(world);
	world.now += state_mirror::kFreshMs;
	LAPILLI_CHECK_EQ(world.stream().at("stale"), Json(false));
	world.now += 1;
	LAPILLI_CHECK_EQ(world.stream().at("stale"), Json(true));
	LAPILLI_CHECK_EQ(world.stream().at("collection"), Json("current"));	//そろい方と新しさは別
	//今届いても、確かめたのが前なら延びない
	world.now += 10;
	(void)world.send(envelope("e1", 2, "confirmed", kMirrorStart + 1));
	LAPILLI_CHECK_EQ(world.stream().at("stale"), Json(true));
	(void)world.send(envelope("e1", 3, "confirmed", world.now));
	LAPILLI_CHECK_EQ(world.stream().at("stale"), Json(false));
	//何も変わらない 2 時間も、確かめが続けば最新のまま
	for (std::int64_t sequence = 4; sequence < 244; ++sequence) {
		world.now += 30'000;
		(void)world.send(envelope("e1", sequence, "confirmed", world.now));
	}
	LAPILLI_CHECK_EQ(world.stream().at("stale"), Json(false));
}

LAPILLI_TEST("先の時刻は信じない") {
	MirrorWorld world;
	(void)opened(world);
	LAPILLI_CHECK_EQ(world.send(envelope("e1", 2, "confirmed", world.now + state_mirror::kClockSlackMs + 1)).at("accepted"), Json(true));
	LAPILLI_CHECK_EQ(world.stream().at("clockAhead"), Json(true));
	LAPILLI_CHECK_EQ(world.stream().at("observedAt"), Json(shared::format_iso_ms(kMirrorStart)));
	(void)world.send(envelope("e1", 3, "confirmed", world.now));
	LAPILLI_CHECK_EQ(world.stream().at("clockAhead"), Json(false));
}

LAPILLI_TEST("ほかの環境・ほかの子・古い世代を名乗る物は、写しを変えない") {
	MirrorWorld world;
	(void)opened(world);
	auto body = envelope("e1", 2, "change", world.now, items({pr_item("a", "failed", kMirrorStart + 9)}));
	LAPILLI_CHECK_EQ(world.send(body, {"env-other", kOffice.worker_id, 3}).at("reason"), Json("identity"));
	LAPILLI_CHECK_EQ(world.send(body, {kOffice.environment_id, "concordia-worker-b", 3}).at("reason"), Json("identity"));
	LAPILLI_CHECK_EQ(world.send(body, {kOffice.environment_id, kOffice.worker_id, 4}).at("reason"), Json("identity"));
	body["generation"] = 2;
	LAPILLI_CHECK_EQ(world.send(body, {kOffice.environment_id, kOffice.worker_id, 2}).at("reason"), Json("stale_generation"));
	LAPILLI_CHECK_EQ(world.shown().at("local-pr/a"), std::string("queued"));
}

LAPILLI_TEST("決めた形の物だけを受ける") {
	MirrorWorld world;
	(void)opened(world);
	const auto refused = [&](const std::function<void(Json&)>& spoil) {
		auto body = envelope("e1", 2, "change", world.now, items({pr_item("a", "running", kMirrorStart + 1)}));
		spoil(body);
		const auto out = world.send(body);
		return out.at("reason") == Json("invalid") ? out.at("detail").get<std::string>() : std::string();
	};
	const auto item = [](Json& body) -> Json& { return body.at("items").at(0); };
	LAPILLI_CHECK_EQ(refused([](Json& body) { body["schemaVersion"] = 2; }), std::string("body.schemaVersion: must be 1"));
	LAPILLI_CHECK_EQ(refused([](Json& body) { body["source"] = "excubitor"; }), std::string("body.source: unexpected value"));
	LAPILLI_CHECK_EQ(refused([](Json& body) { body["organization"] = "x"; }), std::string("body.organization: unknown key"));
	LAPILLI_CHECK_EQ(refused([](Json& body) { body["sequence"] = 0; }), std::string("body.sequence: must be at least 1"));
	LAPILLI_CHECK_EQ(refused([](Json& body) { body["part"] = 1; body["last"] = true; }), std::string("body.part: only with snapshot"));
	LAPILLI_CHECK_EQ(refused([&](Json& body) { item(body)["body"]["reviewerOutput"] = "x"; }), std::string("body.items[0].body.reviewerOutput: unknown key"));
	LAPILLI_CHECK_EQ(refused([&](Json& body) { item(body)["body"].erase("decision"); }), std::string("body.items[0].body.decision: required"));
	LAPILLI_CHECK_EQ(refused([&](Json& body) { item(body)["subject"] = "service/revisor"; }), std::string("body.items[0].subject: unexpected value"));
	LAPILLI_CHECK_EQ(refused([&](Json& body) { item(body)["body"]["title"] = "鍵 ghp_a1b2c3d4e5f6a7b8c9d0"; }), std::string("body.items[0].body.title: looks like a secret"));
	LAPILLI_CHECK_EQ(world.shown().at("local-pr/a"), std::string("queued"));
}
