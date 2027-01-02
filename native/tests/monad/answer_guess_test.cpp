// Domain: control-cards
// 答えを待つ間に次の一覧を作っておく例が、答えてから作った物と同じになる事。外れた時、表が変わった時は、先に作った物を渡さない事。
#include "control_cards/answer_edges.hpp"
#include "control_cards/schema.hpp"
#include "http/routes.hpp"

#include <lapilli/test/check.hpp>

#include <chrono>
#include <filesystem>
#include <random>

#include <unistd.h>

using namespace concordia;
using namespace concordia::control_cards;
namespace trial = concordia::control_cards::monad;
using lapilli::sqlite::Database;

namespace {

constexpr std::int64_t kNow = 1765700000000;

Database open_file(const std::filesystem::path& path) {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	options.wal = true;
	return Database::open(path.string(), options);
}

struct Room {
	std::filesystem::path folder;
	std::optional<ControlCardRepository> cards;
	std::optional<trial::AnswerEdges> edges;
	trial::Followed ahead;

	explicit Room(int count) : folder(std::filesystem::temp_directory_path() / ("cc-guess-" + std::to_string(::getpid()) + "-" + std::to_string(std::random_device{}()))) {
		std::filesystem::create_directories(folder);
		auto db = open_file(folder / "one.db");
		ensure_schema(db);
		cards.emplace(std::move(db));
		for (int i = 0; i < count; ++i) {
			CardSourceItem item;
			item.source_kind = i % 3 == 0 ? "hub:actio" : "actio-triage:2026-12-14";
			item.source_key = "k" + std::to_string(i);
			item.summary = "棚卸しの \"整理案\" " + std::to_string(i);
			if (i % 4 == 0) item.project = "LUD";
			cards->open("card-" + std::to_string(i), item, kNow + i);
		}
		edges.emplace(open_file(folder / "one.db"), open_file(folder / "one.db"), hub::Viewer{"admin", true});
	}
	~Room() {
		edges.reset();
		cards.reset();
		std::error_code ignored;
		std::filesystem::remove_all(folder, ignored);
	}
	void wait_until_ready() {
		edges->wait(ahead);
		while (!ahead.settled()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	//今の口が、この時に返す本文
	std::string shown() {
		http::RouteDeps deps;
		deps.cards = &*cards;
		deps.viewer = [](const lapilli::http::ServerRequest&) { return hub::Viewer{"admin", true}; };
		lapilli::http::ServerRequest request;
		request.method = "GET";
		request.path = "/v1/control/cards";
		return http::Routes(deps).handle(request).body;
	}
};

} // namespace

LAPILLI_TEST("当たった時は、答えてから作った一覧と同じ本文を渡す") {
	Room room(40);
	room.wait_until_ready();
	const auto body = room.edges->answer(room.ahead, trial::Answer{"card-1"}, kNow + 100);	//整理案の 1 枚目
	LAPILLI_CHECK_EQ(room.ahead.tally().used, std::size_t{1});
	LAPILLI_CHECK_EQ(body.text, room.shown());
	LAPILLI_CHECK(body.text.find("\"card-1\"") == std::string::npos);
}

LAPILLI_TEST("外れた時は、先に作った物を使わず、答えてから作る") {
	Room room(40);
	room.wait_until_ready();
	const auto body = room.edges->answer(room.ahead, trial::Answer{"card-20"}, kNow + 100);
	LAPILLI_CHECK_EQ(room.ahead.tally().used, std::size_t{0});
	LAPILLI_CHECK_EQ(room.ahead.tally().made, trial::kLikelyAnswers);
	LAPILLI_CHECK_EQ(body.text, room.shown());
}

LAPILLI_TEST("待つ間にだれかがカードを変えたら、当たっていても古い物を渡さない") {
	Room room(40);
	room.wait_until_ready();
	room.cards->close("card-7", "done", kNow + 50);
	const auto body = room.edges->answer(room.ahead, trial::Answer{"card-1"}, kNow + 100);
	LAPILLI_CHECK_EQ(room.ahead.tally().used, std::size_t{0});
	LAPILLI_CHECK_EQ(body.text, room.shown());
}

LAPILLI_TEST("待ち直し、計算の途中の答え、止める事を重ねても、いつも今の口と同じ本文になる") {
	Room room(120);
	std::mt19937 random(5);
	for (int i = 0; i < 60; ++i) {
		room.edges->wait(room.ahead);
		if (random() % 3 == 0) std::this_thread::sleep_for(std::chrono::microseconds(random() % 1500));
		if (random() % 5 == 0) room.edges->wait(room.ahead);
		if (random() % 7 == 0) room.ahead.stop();
		const auto body = room.edges->answer(room.ahead, trial::Answer{"card-" + std::to_string(random() % 2 ? i : random() % 120)}, kNow + 200 + i);
		LAPILLI_CHECK_EQ(body.text, room.shown());
	}
}
