// Domain: chat-platforms
// 審査の掲示: 候補と指紋・本文・Discord の面
#include "test_forum_fixture.hpp"

#include <algorithm>
#include <string_view>

using namespace test_forum_fixture;

LAPILLI_TEST("候補と指紋・本文・スレッドの名前は TS 版と同じ") {
	const auto& candidates = fixture_candidates();
	Json built = Json::array();
	for (const auto& c : candidates) built.push_back(candidate_json(c));
	LAPILLI_CHECK(same(built, fixture().at("candidates"), "candidates"));
	std::vector<TestForumCandidate> variants(candidates.begin(), candidates.end());
	auto v = candidates[0];
	v.detail.reset();
	v.check_status = "test_ok";
	variants.push_back(v);
	v = candidates[1];
	v.detail.reset();
	variants.push_back(v);
	v = candidates[2];
	v.detail.reset();
	variants.push_back(v);
	v = candidates[0];
	v.url = "https://example.com/pr/42";
	variants.push_back(v);
	v = candidates[0];
	v.repo_origin = "plain";
	v.title = "a\n\nb\r\nc";
	variants.push_back(v);
	const auto& render = fixture().at("render");
	LAPILLI_CHECK_EQ(variants.size(), render.size());
	for (std::size_t i = 0; i < variants.size() && i < render.size(); ++i) {
		const auto& r = render[i];
		const auto what = "render " + std::to_string(i);
		LAPILLI_CHECK(same(candidate_json(variants[i]), r.at("candidate"), what + " candidate"));
		LAPILLI_CHECK(same(Json(test_forum_starter_content(variants[i])), r.at("starter"), what + " starter"));
		LAPILLI_CHECK(same(Json(test_forum_status_change_message(variants[i])), r.at("status"), what + " status"));
		LAPILLI_CHECK(same(Json(test_forum_thread_name(variants[i])), r.at("threadName"), what + " name"));
		LAPILLI_CHECK(same(Json(test_forum_merged_message(variants[i].pr_number)), r.at("merged"), what + " merged"));
	}
}

namespace {

//道具が名前で並べた場面と、面への 1 回の呼び出し
enum class Act { create, update, status, merged, merged_elsewhere, close, clear };
struct Step {
	std::string_view name;
	Act act;
	std::size_t candidate = 0;
	const char* text = "";	//閉じる理由、または操作面のメッセージ
};
constexpr Step kSteps[] = {
	{"create-all-tags", Act::create, 0},
	{"create-failed-tags", Act::create, 1},
	{"create-no-tags", Act::create, 2},
	{"create-missing-tag", Act::create, 1},
	{"create-no-forum", Act::create, 0},
	{"create-not-forum", Act::create, 0},
	{"create-fails", Act::create, 0},
	{"create-empty-forum-id", Act::create, 0},
	{"update-archived-changed", Act::update, 0},
	{"update-open-same", Act::update, 0},
	{"update-same-tags-reordered", Act::update, 0},
	{"update-no-starter", Act::update, 3},
	{"update-forum-gone", Act::update, 4},
	{"update-missing-tag", Act::update, 2},
	{"update-unknown", Act::update, 0},
	{"update-not-thread", Act::update, 0},
	{"update-fetch-error", Act::update, 0},
	{"status-archived", Act::status, 1},
	{"status-open-test-ok", Act::status, 0},
	{"status-private-thread", Act::status, 3},
	{"status-unknown", Act::status, 0},
	{"status-send-fails-archived", Act::status, 2},
	{"merged-archived", Act::merged},
	{"merged-open", Act::merged_elsewhere},
	{"merged-unknown", Act::merged_elsewhere},
	{"close-open", Act::close, 0, "merged"},
	{"close-archived", Act::close, 0, "candidate-unavailable"},
	{"close-unknown", Act::close, 0, "spawn-target-updated"},
	{"close-fails", Act::close, 0, "merged"},
	{"clear-none", Act::clear, 0, ""},
	{"clear-archived", Act::clear, 0, "c-1"},
	{"clear-unknown", Act::clear, 0, "c-1"},
	{"clear-no-message", Act::clear, 0, "c-1"},
};

Json run(TestForumAdapter& a, const Step& step) {
	const auto& candidate = fixture_candidates().at(step.candidate);
	switch (step.act) {
		case Act::create: return Json{{"threadId", a.create(candidate)}};
		case Act::update: a.update(surface_row(), candidate); break;
		case Act::status: a.post_status_change(surface_row(), candidate); break;
		case Act::merged: a.post_merged(surface_row(), merged_terminal("LUDIARS/Concordia", 42, std::string(40, 'f'))); break;
		case Act::merged_elsewhere: a.post_merged(surface_row(), merged_terminal("x", 7, std::nullopt)); break;
		case Act::close: a.close(surface_row(), step.text); break;
		case Act::clear: a.clear_controls(*step.text ? surface_row(step.text) : surface_row()); break;
	}
	return nullptr;
}

} // namespace

LAPILLI_TEST("Discord の面 (作成・編集・知らせ・閉じる・操作面を外す) は TS 版と同じ") {
	for (const auto& k : fixture().at("discord")) {
		const auto name = k.at("name").get<std::string>();
		const auto* step = std::ranges::find(kSteps, name, &Step::name);
		LAPILLI_CHECK(step != std::end(kSteps));
		if (step == std::end(kSteps)) continue;
		auto d = std::make_shared<FakeDiscord>();
		const auto& setup = k.at("setup");
		d->forum = setup.contains("forum") ? setup.at("forum") : Json(nullptr);
		if (setup.contains("threads")) d->threads = setup.at("threads");
		auto adapter = test_forum_discord_adapter(fake_port(d), k.at("forumId").get<std::string>());
		Json actual;
		try {
			actual = Json{{"result", run(adapter, *step)}};
		} catch (const std::exception& e) {
			actual = Json{{"error", e.what()}};
		}
		Json expected = k.contains("error") && !k.at("error").is_null() ? Json{{"error", k.at("error")}} : Json{{"result", k.contains("result") ? k.at("result") : Json(nullptr)}};
		LAPILLI_CHECK(same(actual, expected, "discord " + name));
		LAPILLI_CHECK(same(d->log, k.at("log"), "discord log " + name));
	}
}
