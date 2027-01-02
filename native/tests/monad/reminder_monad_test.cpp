// Domain: control-cards
// カードの催促の試作 (窓の無い行動 + 宣言から作ったつなぎ) が、今の実装 run_reminders と同じ結果になる事。
// 同じ中身の DB を 2 つ作り、同じ時計、同じ送り手、同じ途中の変更を与えて、送った物、警告、DB の中身を比べる。
#include "card-reminder.harmony.hpp"
#include "control_cards/reminder.hpp"
#include "control_cards/reminder_edges.hpp"
#include "control_cards/schema.hpp"

#include <lapilli/test/check.hpp>

#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <functional>
#include <random>
#include <stdexcept>

#include <unistd.h>

using namespace concordia;
using namespace concordia::control_cards;
namespace trial = concordia::control_cards::monad;
using lapilli::sqlite::Database;

namespace {

constexpr std::int64_t kMinute = 60'000, kHour = 60 * kMinute;
constexpr std::int64_t kNow = 1765700000000;

Database open_file(const std::filesystem::path& path) {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	options.wal = true;
	return Database::open(path.string(), options);
}

struct Folder {
	std::filesystem::path path;
	Folder() : path(std::filesystem::temp_directory_path() / ("cc-monad-" + std::to_string(::getpid()) + "-" + std::to_string(std::random_device{}()))) { std::filesystem::create_directories(path); }
	~Folder() {
		std::error_code ignored;
		std::filesystem::remove_all(path, ignored);
	}
};

void zone(const char* name) {
	::setenv("TZ", name, 1);
	::tzset();
}

//送り手が見た物と、片方の世界
struct World {
	std::filesystem::path path;
	ControlCardRepository repo;
	std::int64_t now = kNow;
	std::vector<std::string> log;	//送った物と警告
	//送っている間に起きる事 (時計が進む、だれかがカードを変える)
	std::function<void(World&, std::size_t)> meanwhile = [](World&, std::size_t) {};
	std::size_t sends = 0;
	unsigned mood = 0;	//送り手の機嫌の種
	bool reliable = false;	//必ず届く送り手か

	explicit World(const std::filesystem::path& file) : path(file), repo([&] {
		auto db = open_file(file);
		ensure_schema(db);
		return ControlCardRepository(std::move(db));
	}()) {}

	std::optional<std::string> deliver(std::string_view id, const std::string& text, const std::optional<std::string>& mention, bool owned) {
		const auto number = sends++;
		const auto luck = (std::hash<std::string_view>{}(id) ^ mood) % 7;
		log.push_back("send " + std::string(id) + " " + mention.value_or("-") + " " + text);
		meanwhile(*this, number);
		if (reliable) return "channel";
		if (luck == 0) throw std::runtime_error("boom " + std::string(id));
		if (owned || luck == 1) return std::nullopt;
		return "channel-" + std::to_string(luck);
	}
	std::string rows() {
		auto db = open_file(path);
		std::string out;
		auto cards = db.prepare("SELECT id, state, remind_at, updated_at, summary FROM control_cards ORDER BY id");
		cards.for_each([&](const auto& row) { for (int i = 0; i < 5; ++i) out += row.column_text(i) + "|"; out += "\n"; });
		auto reminders = db.prepare("SELECT card_id, sent_at, channel, text FROM control_card_reminders ORDER BY id");
		reminders.for_each([&](const auto& row) { for (int i = 0; i < 4; ++i) out += row.column_text(i) + "|"; out += "\n"; });
		return out;
	}
	std::vector<std::string> by_ports() {
		return run_reminders(ReminderPorts{repo, [this](const ReminderInput& input) { return deliver(input.card.id, input.text, input.mention_user_id, input.card.owner_user_id.has_value()); },
			[this] { return now; }, is_quiet_hours_local, [this](const std::string& text) { log.push_back("warn " + text); }});
	}
};

struct MonadWorld : World {
	trial::ReminderEdges edges;
	trial::Ahead<trial::ReminderEdges> ahead;
	explicit MonadWorld(const std::filesystem::path& file) : World(file), edges(open_file(file),
		[this](const trial::Message& message) { return deliver(message.card_id, message.text, message.mention_user_id, message.owner_user_id.has_value()); },
		[this] { return trial::local_time(now); }, [this](const std::string& text) { log.push_back("warn " + text); }) {}
};

//同じ乱数で、両方の世界に同じ事をする
class Twins {
public:
	explicit Twins(unsigned seed) : random_(seed), ports(folder_.path / "ports.db"), monad(folder_.path / "monad.db") {
		ports.mood = monad.mood = seed;
	}
	void both(const std::function<void(World&)>& change) {
		change(ports);
		change(monad);
	}
	void add(int count) {
		static const std::vector<std::string> kinds{"hub:actio", "owner-task", "human-command", "kaizen-proposal", "agent-proposal", "nexus"};
		static const std::vector<std::string> people{"neco", "123456789012345678", ""};
		for (int i = 0; i < count; ++i) {
			const auto id = "card-" + std::to_string(number_++);
			CardSourceItem item;
			item.source_kind = kinds[pick(kinds.size())];
			item.source_key = id;
			item.card_kind = pick(2) ? CardKind::human_action : CardKind::human_judgment;
			item.summary = pick(5) ? "見て  ほしい @everyone " + id : std::string(900, 'x');
			if (pick(2)) item.project = pick(4) ? "LUD" : "";
			if (pick(2)) item.link = "https://example.test/" + id;
			if (pick(4) == 0) item.owner_user_id = "user-a";
			const auto now = ports.now;
			item.raised_at = now - static_cast<std::int64_t>(pick(5)) * kHour;
			CardTriagePatch patch;
			if (pick(3) != 0) patch.remind_at = pick(6) == 0 ? std::optional<std::int64_t>() : now + static_cast<std::int64_t>(pick(180)) * kMinute - 60 * kMinute;
			if (pick(3) == 0) patch.assignee = people[pick(people.size())];
			if (pick(4) == 0) patch.reminder_text = "<@999> 確認して";
			both([&](World& world) {
				world.repo.open(id, item, now);
				world.repo.triage(id, patch, "human:k", now);
			});
			ids_.push_back(id);
		}
	}
	//人がカードを捌く、閉じる、文を直す
	void edit() {
		if (ids_.empty()) return;
		const auto id = ids_[pick(ids_.size())];
		const auto now = ports.now;
		switch (pick(3)) {
		case 0: both([&](World& world) { world.repo.close(id, "done", now); }); break;
		case 1: {
			CardTriagePatch patch;
			patch.remind_at = now + static_cast<std::int64_t>(pick(90)) * kMinute - 30 * kMinute;
			both([&](World& world) { world.repo.triage(id, patch, "human:k", now); });
			break;
		}
		default: {
			CardSourceItem item;
			item.summary = "直した文 " + std::to_string(pick(1000));
			both([&](World& world) { world.repo.refresh(id, item, now); });
		}
		}
	}
	void same(const std::vector<std::string>& by_ports, const std::vector<std::string>& by_monad) {
		LAPILLI_CHECK(by_ports == by_monad);
		LAPILLI_CHECK(ports.log == monad.log);
		LAPILLI_CHECK_EQ(ports.now, monad.now);
		LAPILLI_CHECK_EQ(ports.rows(), monad.rows());
	}
	std::size_t pick(std::size_t below) { return std::uniform_int_distribution<std::size_t>(0, below - 1)(random_); }

private:
	Folder folder_;
	std::mt19937 random_;
	int number_ = 0;
	std::vector<std::string> ids_;

public:
	World ports;
	MonadWorld monad;
};

} // namespace

LAPILLI_TEST("まとめて 1 回で読む形は、今の実装と同じ物を送り、同じ記録を残す") {
	zone("Asia/Tokyo");
	for (unsigned seed = 0; seed < 60; ++seed) {
		Twins twins(seed);
		for (int tick = 0; tick < 6; ++tick) {
			twins.add(static_cast<int>(twins.pick(40)));
			const auto by_ports = twins.ports.by_ports();
			twins.same(by_ports, trial::run(twins.monad.edges));
			twins.both([](World& world) { world.now += 20 * kMinute; });
		}
		LAPILLI_CHECK(!twins.ports.log.empty());
	}
}

LAPILLI_TEST("送っている間に時が進み、その間に時刻の来たカードも、今の実装と同じに送る") {
	zone("Asia/Tokyo");
	std::size_t sent = 0;
	for (unsigned seed = 100; seed < 130; ++seed) {
		Twins twins(seed);
		twins.add(60);
		twins.both([](World& world) { world.meanwhile = [](World& here, std::size_t number) { here.now += static_cast<std::int64_t>(number % 4) * 7 * kMinute; }; });
		const auto by_ports = twins.ports.by_ports();
		sent += by_ports.size();
		twins.same(by_ports, trial::run(twins.monad.edges));
	}
	LAPILLI_CHECK(sent > 100);
}

LAPILLI_TEST("送っている間に、だれかがカードを閉じ、予定を変え、文を直しても、今の実装と同じ") {
	zone("Asia/Tokyo");
	for (unsigned seed = 200; seed < 230; ++seed) {
		Twins twins(seed);
		twins.add(50);
		twins.both([](World& world) {
			world.meanwhile = [](World& here, std::size_t number) {
				const auto id = "card-" + std::to_string((number * 7 + 11) % 50);
				if (number % 3 == 0) here.repo.close(id, "done", here.now);
				CardSourceItem item;
				item.summary = "途中で直した";
				if (number % 3 == 1) here.repo.refresh(id, item, here.now);
				CardTriagePatch patch;
				patch.remind_at = here.now - kHour;
				if (number % 3 == 2) here.repo.triage(id, patch, "human:k", here.now);
			};
		});
		const auto by_ports = twins.ports.by_ports();
		twins.same(by_ports, trial::run(twins.monad.edges));
	}
}

LAPILLI_TEST("次に動く時刻まで寝る形は、1 分ごとの見直しと同じ物を、同じ分に送る") {
	for (const auto* place : {"Asia/Tokyo", "America/New_York"}) {
		zone(place);
		for (unsigned seed = 300; seed < 312; ++seed) {
			Twins twins(seed);
			const bool reliable = seed % 2 == 0;
			twins.both([reliable](World& world) { world.reliable = reliable; });
			twins.add(30);
			int asleep = 0;
			for (int minute = 0; minute < 1500; ++minute) {
				if (twins.pick(40) == 0) twins.edit();
				if (twins.pick(300) == 0) twins.add(1);
				//時計がずれる: 進む、戻る
				if (twins.pick(400) == 0) {
					const auto by = (static_cast<std::int64_t>(twins.pick(2000)) - 1000) * kMinute;
					twins.both([by](World& world) { world.now += by; });
				}
				const auto by_ports = twins.ports.by_ports();
				const auto by_monad = twins.monad.ahead.tick(twins.monad.edges);
				LAPILLI_CHECK(by_ports == by_monad);
				asleep += twins.monad.ahead.asleep() ? 1 : 0;
				twins.both([](World& world) { world.now += kMinute; });
			}
			twins.same({}, {});
			//届かないカードが残る間は、今の実装と同じに毎分やり直すので寝ない
			if (reliable) LAPILLI_CHECK(asleep > 1200);
		}
	}
	//夏時間に変わる夜 (2026-03-08、ニューヨーク) も、深夜帯の終わりがずれない
	zone("America/New_York");
	Twins twins(7);
	twins.both([](World& world) { world.now = 1772938800000; });	//2026-03-07 22:00 の現地時刻
	twins.add(40);
	for (int minute = 0; minute < 12 * 60; ++minute) {
		const auto by_ports = twins.ports.by_ports();
		LAPILLI_CHECK(by_ports == twins.monad.ahead.tick(twins.monad.edges));
		twins.both([](World& world) { world.now += kMinute; });
	}
	twins.same({}, {});
	LAPILLI_CHECK(!twins.ports.log.empty());
}

LAPILLI_TEST("だれも変えず、時刻も来ない間は、表を読まない") {
	zone("Asia/Tokyo");
	struct Counted {
		trial::ReminderEdges& edges;
		int peeks = 0, reads = 0;
		auto version() { return edges.version(); }
		auto peek() { ++peeks; return edges.peek(); }
		auto read() { ++reads; return edges.read(); }
		auto clock() { return edges.clock(); }
		auto send(const trial::Message& message) { return edges.send(message); }
		void warn(const trial::Warning& warning) { edges.warn(warning); }
		void keep_reminder(const trial::Reminder& reminder) { edges.keep_reminder(reminder); }
		void keep_schedule(const trial::Schedule& schedule) { edges.keep_schedule(schedule); }
		auto together() { return edges.together(); }
	};
	Folder folder;
	MonadWorld world(folder.path / "one.db");
	CardSourceItem item;
	item.source_kind = "human-command";
	item.source_key = "k";
	item.summary = "見て";
	item.raised_at = world.now;
	world.repo.open("card-a", item, world.now);
	Counted counted{world.edges};
	trial::Ahead<Counted> ahead;
	for (int minute = 0; minute < 60; ++minute, world.now += kMinute) LAPILLI_CHECK(ahead.tick(counted).empty());
	LAPILLI_CHECK_EQ(counted.peeks, 1);
	LAPILLI_CHECK_EQ(counted.reads, 0);
	//カードが閉じた、予定が変わった: 次の回で気付く
	CardTriagePatch patch;
	patch.remind_at = world.now;
	world.repo.triage("card-a", patch, "human:k", world.now);
	static_cast<void>(ahead.tick(counted));
	LAPILLI_CHECK_EQ(counted.reads, 1);
	LAPILLI_CHECK_EQ(world.sends, std::size_t{1});
}
