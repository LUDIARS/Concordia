// Domain: daily-goal-run
// P9 のデイリーゴール (計画の決定 71): 純関数・文面・Memoria への要求と、投稿 → 登録 → 確認 → 知らせ → 締切 → まとめの手順が、
// TS 版 (native/parity/tools/daily-goals.mjs) と同じか。Discord は期待値と同じ状態を REST の形で返す偽物。
#include "daily_goals/discord.hpp"
#include "daily_goals/evidence.hpp"
#include "daily_goals/texts.hpp"
#include "http/daily_goal_routes.hpp"
#include "settings_support.hpp"
#include "thinking_support.hpp"

#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <concepts>
#include <ctime>

#ifdef _WIN32
#include "support/msvc/posix_shim.hpp"
#else
#include <stdlib.h>
#endif

using namespace concordia;
using namespace concordia::test;
using namespace concordia::daily_goals;

namespace {

const std::string kGuild = "100000000000000001";
const std::string kBot = "100000000000000060";
const std::string kBoss = "100000000000000052";

const Json& fixture() {
	static const Json kData = [] {
		//日本時間。Windows の CRT は地名の TZ を読まないので、両方で通る書き方にする
		setenv("TZ", "JST-9", 1);
#ifdef _WIN32
		_tzset();
#else
		tzset();
#endif
		return load_fixture("daily-goals.json");
	}();
	return kData;
}

//---- 期待値の JSON から

const Json& at(const Json& value, const char* key) {
	static const Json kNull = nullptr;
	const auto it = value.find(key);
	return it == value.end() ? kNull : *it;
}
std::string str(const Json& value, const char* key) { return org::text_of(value, key).value_or(""); }

Goal goal_of(const Json& row) {
	Goal out;
	out.id = str(row, "id");
	out.date = str(row, "date");
	out.project = str(row, "project");
	out.repo_path = str(row, "repoPath");
	out.goal_text = str(row, "goalText");
	out.acceptance = strings_from(at(row, "acceptance"));
	out.task_ids = strings_from(at(row, "actioTaskIds"));
	out.permissions = permissions_from(at(row, "permissions"));
	out.confirmed_by = confirmer_from(at(row, "confirmedBy"));
	out.confirmed_at = row.value("confirmedAt", std::int64_t{0});
	out.status = str(row, "status");
	out.remaining = at(row, "remaining");
	out.progress = at(row, "acceptanceProgress");
	return out;
}

Checkpoint checkpoint_of(const Json& row) {
	Checkpoint out;
	out.at = row.at("at").get<std::int64_t>();
	out.kind = str(row, "kind");
	out.evidence = evidence_from(at(row, "evidence"));
	out.report = org::text_of(row, "report");
	if (at(row, "judgment").is_object()) out.judgment = judgment_from(row.at("judgment"));
	return out;
}

Day day_of(const Json& row) {
	Day out;
	out.business_date = str(row, "businessDate");
	out.close_state = str(row, "closeState");
	out.diary_state = str(row, "diaryState");
	out.note_state = str(row, "noteState");
	out.summary_title = org::text_of(row, "summaryTitle");
	out.diary_url = org::text_of(row, "diaryUrl");
	out.note_url = org::text_of(row, "noteUrl");
	out.error = org::text_of(row, "error");
	return out;
}

Actor actor_of(const Json& row) {
	return {str(row, "userId"), str(row, "guildId"), str(row, "channelId"), std::nullopt, row.at("isBot") == true, row.at("isWebhook") == true, staff::parse_role(str(row, "role"))};
}

template <class T, std::invocable<const Json&> F>
std::vector<T> list_of(const Json& rows, F&& make) {
	std::vector<T> out;
	for (const auto& row : rows) out.push_back(make(row));
	return out;
}

EvidencePr pr_of(const Json& row) {
	return {str(row, "repo_origin"), row.at("number").get<std::int64_t>(), str(row, "state"), str(row, "review_state"), row.at("updated_at").get<std::int64_t>(), str(row, "title")};
}
EvidenceItem item_of(const Json& row) { return evidence_from(Json{{"items", Json::array({row})}}).items.front(); }
Json items_json(const std::vector<EvidenceItem>& items) { return to_json(Evidence{items, Json::object(), {}}).at("items"); }

//比べる形の message: 本文・部品・メンションする人
Json message_view(const Json& message) {
	const auto& mentions = message.at("allowed_mentions");
	return Json{{"content", message.at("content")}, {"components", message.value("components", Json::array())}, {"users", mentions.value("users", Json::array())}};
}

//---- 純関数

Json collect_case(const Json& args) {
	const auto& from = args[1];
	const auto read = [&from](const char* key) -> const Json& {
		if (from.at(key).is_null()) throw std::runtime_error("down");
		return from.at(key);
	};
	EvidencePorts ports;
	ports.git = [&](const std::string&, const std::vector<std::string>&) { return read("log").get<std::string>(); };
	ports.repo_origin = [&](const std::string&) { return org::text_of(from, "origin"); };
	ports.prs_by_repo = [&](const std::string&) { return list_of<EvidencePr>(read("prs"), pr_of); };
	ports.local_prs = [&](const std::string&) {
		return list_of<EvidenceLocalPr>(read("local"), [](const Json& row) {
			return EvidenceLocalPr{str(row, "id"), row.at("number").get<double>(), str(row, "status"), str(row, "checkStatus"), str(row, "title"), str(row, "updatedAt")};
		});
	};
	ports.task_status = [&](const std::string&, const std::string& id) { return read("tasks").at(id).get<std::string>(); };
	return to_json(collect_evidence(ports, goal_of(args[0]), args[2].get<std::int64_t>()));
}

Json reading_case(const std::string& fn, const Json& args) {
	if (fn == "isNoGoalPost") return is_no_goal_post(args[0].get<std::string>());
	if (fn == "isStructuredPost") return is_structured_post(args[0].get<std::string>());
	if (fn == "parseStructuredPost") return to_json(parse_structured_post(args[0].get<std::string>()));
	if (fn == "parsePermissionWords") return to_json(parse_permission_words(args[0].get<std::string>()));
	if (fn == "parseExtractionOutput") {
		const auto parsed = parse_extraction(args[0]);
		return parsed ? to_json(*parsed) : Json(nullptr);
	}
	if (fn == "guardExtraction") {
		const auto guarded = guard_extraction(args[0].get<std::string>(), extracted_from(args[1]));
		return Json{{"extracted", to_json(guarded.extracted)}, {"dropped", guarded.dropped}};
	}
	if (fn == "evaluateDraft") {
		const auto decision = evaluate_draft(args[0].is_null() ? std::nullopt : std::optional(extracted_from(args[0])),
			args[1].is_null() ? std::nullopt : std::optional(ProjectTarget{str(args[1], "project"), str(args[1], "repoPath")}));
		if (!decision.goal) return Json{{"status", "missing"}, {"missing", decision.missing}, {"projectUnresolved", decision.project_unresolved}};
		const auto& goal = *decision.goal;
		return Json{{"status", "complete"}, {"goal", Json{{"project", goal.project}, {"repoPath", goal.repo_path}, {"goalText", goal.goal_text}, {"acceptance", goal.acceptance},
			{"actioTaskIds", goal.task_ids}, {"permissions", to_json(goal.permissions)}}}};
	}
	if (fn == "authorizeConfirmer") {
		const auto refused = refuse_confirmer(actor_of(args[0]), permissions_from(args[1]));
		return refused ? Json{{"ok", false}, {"reason", *refused}} : Json{{"ok", true}};
	}
	const auto capped = cap_permissions(actor_of(args[0]), permissions_from(args[1]));	//capPermissions
	Json dropped = Json::array();
	for (const auto key : capped.dropped) dropped.push_back(kPermissionKeys[key]);
	return Json{{"permissions", to_json(capped.permissions)}, {"dropped", dropped}};
}

std::optional<Json> time_case(const std::string& fn, const Json& args) {
	const auto text = [&](std::size_t i) { return args[i].get<std::string>(); };
	const auto number = [&](std::size_t i) { return args[i].get<std::int64_t>(); };
	if (fn == "businessDateOf") return business_date_of(number(0), text(1));
	if (fn == "deadlineOf") return deadline_of(text(0), text(1));
	if (fn == "describeDeadline") return describe_deadline(text(0), text(1));
	if (fn == "isNearDeadline") return is_near_deadline(text(0), number(1), text(2));
	if (fn == "isPastDeadline") return is_past_deadline(text(0), number(1), text(2));
	if (fn == "addDays") return add_days(text(0), args[1].get<int>());
	if (fn == "resolveDailyGoalConfig") {
		const auto config = read_config([&](const std::string& key) { return org::text_of(args[0], key.c_str()); });
		return Json{{"checkpointMinutes", config.checkpoint_minutes}, {"dayBoundary", config.boundary}, {"reminderTime", config.reminder}};
	}
	if (fn == "decideReminder") {
		const auto& in = args[0];
		return should_remind({in.at("now").get<std::int64_t>(), in.at("reminderAt").get<std::int64_t>(), in.at("deadlineAt").get<std::int64_t>(), str(in, "reminderState"),
				   in.at("hasGoal") == true, in.at("hasDraft") == true, in.at("noGoal") == true})
			? "notify"
			: "skip";
	}
	return std::nullopt;
}

std::optional<Json> judgment_case(const std::string& fn, const Json& args) {
	if (fn == "normalizeJudgment") {
		const auto judgment = normalize_judgment(args[0], strings_from(args[1]), evidence_from(args[2]));
		return judgment ? to_json(*judgment) : Json(nullptr);
	}
	if (fn == "reachedByJudgment") {
		const auto reached = reached_by(strings_from(args[0].at("acceptance")), judgment_from(args[1]));
		return Json{{"reached", reached.reached}, {"progress", reached.progress}};
	}
	if (fn == "isCheckpointDue") {
		return is_checkpoint_due(goal_of(args[0]), args[1].is_null() ? std::nullopt : std::optional(args[1].get<std::int64_t>()), args[2].get<std::int64_t>(), args[3].get<std::int64_t>());
	}
	if (fn == "decideProgressAlert") {
		const auto state = [](const Json& row) { return AlertState{row.at("streakSince").is_null() ? std::nullopt : std::optional(row.at("streakSince").get<std::int64_t>()), row.at("count").get<std::int64_t>()}; };
		const auto decision = decide_alert(state(args[0]), args[1].get<std::string>(), args[2].get<std::int64_t>());
		Json out{{"notify", decision.kind.has_value()}, {"next", Json{{"streakSince", decision.next.streak_since ? Json(*decision.next.streak_since) : Json(nullptr)}, {"count", decision.next.count}}}};
		if (decision.kind) out["kind"] = *decision.kind;
		return out;
	}
	if (fn == "parseCommitLog") return items_json(parse_commit_log(args[0].get<std::string>()));
	if (fn == "prEvidence") return items_json(pr_evidence(list_of<EvidencePr>(args[0], pr_of), args[1].get<std::int64_t>()));
	if (fn == "repoEvidenceGitArgs") return commit_log_args(args[0].get<std::int64_t>());
	if (fn == "collect") return collect_case(args);
	return std::nullopt;
}

std::optional<Json> text_case(const std::string& fn, const Json& args) {
	if (fn == "buildExtractionPrompt") return extraction_prompt(args[0].get<std::string>());
	if (fn == "buildJudgePrompt") {
		const auto& in = args[0];
		return judge_prompt({str(in, "goalText"), strings_from(in.at("acceptance")), evidence_from(in.at("evidence")), in.at("elapsedMinutes").get<double>(), in.at("remainingMinutes").get<double>()});
	}
	if (fn == "draftReply") {
		const auto& in = args[0];
		return draft_reply({in.at("extracted").is_null() ? std::nullopt : std::optional(extracted_from(in.at("extracted"))), org::text_of(in, "project"), strings_from(in.at("missing")), org::text_of(in, "failure")});
	}
	if (fn == "registeredReply") {
		std::vector<Permission> dropped;
		for (const auto& key : args[1].at("droppedPermissions")) dropped.push_back(key == "merge" ? kMerge : kDeploy);
		return registered_reply(goal_of(args[0]), dropped, str(args[1], "deadline"), args[1].at("nearDeadline") == true);
	}
	if (fn == "noGoalReply") return no_goal_reply(args[0].get<std::string>());
	if (fn == "channelTopic") return channel_topic();
	if (fn == "goalCard") {
		const auto& in = args[0];
		return message_view(goal_card("goal-g1", {goal_of(in.at("goal")), list_of<Checkpoint>(in.at("checkpoints"), checkpoint_of),
			list_of<TimelineEntry>(in.at("timeline"), [](const Json& row) { return TimelineEntry{row.at("at").get<std::int64_t>(), str(row, "text")}; }), in.at("now").get<std::int64_t>(), str(in, "dayBoundary")}));
	}
	if (fn == "reminderCard") return message_view(reminder_card("reminder-2026-10-10", args[0].get<std::string>()));
	if (fn == "summaryCard") return message_view(day_summary_card("summary-2026-10-10", day_of(args[0]), list_of<Goal>(args[1], goal_of)));
	if (fn == "buildAlertText") return alert_text(goal_of(args[0]), judgment_from(args[1]), args[2].get<std::string>());
	if (fn == "alertMessage") return message_view(alert_message(args[0].get<std::string>(), args[1].get<std::string>()));
	if (fn == "buildDaySummary") {
		const auto& in = args[0];
		const auto goals = list_of<SummaryGoal>(in.at("goals"), [](const Json& row) {
			return SummaryGoal{goal_of(row.at("goal")), list_of<EvidenceItem>(row.at("evidence"), item_of), row.at("lastJudgment").is_null() ? std::nullopt : std::optional(judgment_from(row.at("lastJudgment")))};
		});
		const auto drafts = list_of<Draft>(in.at("drafts"), [](const Json& row) {
			Draft out;
			out.text_parts = strings_from(row.at("textParts"));
			out.missing = strings_from(row.at("missing"));
			return out;
		});
		const auto summary = day_summary(str(in, "date"), goals, drafts, in.at("noGoal") == true);
		return summary ? Json{{"title", summary->title}, {"markdown", summary->markdown}} : Json(nullptr);
	}
	return std::nullopt;
}

//C++ 版が変えた所を期待値に当てる。引用は {field, quote} の並びで答えさせ、origin の分からない repo は Revisor も未取得にする
Json expected_of(const Json& entry) {
	auto want = entry.at("result");
	if (entry.at("fn") != "buildExtractionPrompt") return want;
	const std::string from = R"("quotes":{"project":"<本文の引用>","goalText":"<本文の引用>","acceptance.0":"<本文の引用>","permissions.test":"<本文の引用>"}})";
	const std::string to = R"("quotes":[{"field":"project","quote":"<本文の引用>"},{"field":"goalText","quote":"<本文の引用>"},{"field":"acceptance.0","quote":"<本文の引用>"},{"field":"permissions.test","quote":"<本文の引用>"}]})";
	auto text = want.get<std::string>();
	const auto found = text.find(from);
	LAPILLI_CHECK(found != std::string::npos);
	return text.replace(found, from.size(), to);
}

//---- 手順

struct FakeDiscord {
	Json state;
	Json fail = Json::object();
	long long next_id = 200000000000000001;

	static lapilli::http::ClientResponse answer(int status, const Json& body) {
		lapilli::http::ClientResponse out;
		out.status = status;
		out.body = lapilli::json::stringify(body);
		return out;
	}
	Json* find(const char* list, const std::string& id) {
		for (auto& row : state.at(list)) {
			if (row.at("id") == id) return &row;
		}
		return nullptr;
	}
	//1 回だけ落とす。lost は書いた後に応答を失う
	lapilli::http::ClientResponse guarded(const char* op, const std::function<Json()>& run) {
		const auto how = fail.value(op, Json(nullptr));
		fail.erase(op);
		if (how.is_number()) return answer(how.get<int>(), Json{{"message", "x"}});
		const auto body = run();
		if (how == "lost") throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::timeout, "response lost");
		return body.is_null() ? answer(404, Json{{"code", 10008}}) : answer(200, body);
	}
	Json post(const std::string& channel, const Json& body) {
		const auto view = message_view(body);
		if (body.contains("nonce")) LAPILLI_CHECK(body.at("enforce_nonce") == true);
		state["messages"].push_back(Json{{"id", std::to_string(next_id++)}, {"channel", channel}, {"author", kBot}, {"content", view.at("content")}, {"components", view.at("components")},
			{"users", view.at("users")}, {"reference", body.contains("message_reference") ? body.at("message_reference").at("message_id") : Json(nullptr)}, {"nonce", body.value("nonce", Json(nullptr))}});
		return Json{{"id", state["messages"].back().at("id")}};
	}
	lapilli::http::ClientResponse messages(const std::string& method, const std::string& channel, const std::vector<std::string>& parts, const Json& body) {
		if (parts.size() == 5) {
			return guarded("thread", [&] {
				LAPILLI_CHECK(body.at("auto_archive_duration") == 1440);
				state["threads"].push_back(Json{{"id", parts[3]}, {"name", body.at("name")}, {"parent", channel}});
				return Json{{"id", parts[3]}};
			});
		}
		if (method == "PATCH") {
			return guarded("edit", [&]() -> Json {
				auto* row = find("messages", parts[3]);
				if (!row) return nullptr;
				(*row)["content"] = body.at("content");
				(*row)["components"] = body.at("components");
				return Json{{"id", parts[3]}};
			});
		}
		if (method == "POST") return guarded(body.contains("message_reference") ? "reply" : find("threads", channel) ? "thread_send" : "send", [&] { return post(channel, body); });
		return guarded("recent", [&] {
			Json out = Json::array();
			for (auto it = state.at("messages").rbegin(); it != state.at("messages").rend(); ++it) {
				if (it->at("channel") == channel) out.push_back(Json{{"id", it->at("id")}, {"author", Json{{"id", it->at("author")}}}, {"content", it->at("content")}});
			}
			return out;
		});
	}
	lapilli::http::ClientResponse handle(const lapilli::http::ClientRequest& request) {
		const auto target = request.url.substr(notify::kDiscordApiBase.size());
		const auto path = target.substr(0, target.find('?'));
		const auto body = request.body.empty() ? Json(nullptr) : lapilli::json::parse(request.body);
		const auto parts = lapilli::text::split(path.substr(1), '/');
		if (path == "/users/@me") return answer(200, Json{{"id", kBot}});
		if (path == "/guilds/" + kGuild + "/channels") return answer(200, state.at("channels"));
		if (parts.size() > 2 && parts[2] == "messages") return messages(request.method, parts[1], parts, body);
		if (request.method == "GET") {
			return guarded("fetch", [&]() -> Json { return find("threads", parts[1]) ? Json{{"id", parts[1]}, {"type", 11}, {"guild_id", kGuild}} : Json(nullptr); });
		}
		return guarded("topic", [&] {
			auto& row = *find("channels", parts[1]);
			for (const auto& [key, value] : body.items()) row[key] = value;
			return row;
		});
	}
};

struct Scenario {
	const Json& data = fixture();
	std::shared_ptr<TempDb> files;
	FakeNexus* nexus;	//あれば、考える仕事を本物の台帳に頼む
	std::int64_t now = 0;
	int ids = 0;
	Json ports{{"evidence", Json{{"items", Json::array()}, {"taskStatuses", Json::object()}, {"unavailable", Json::array()}}},
		{"judge", Json{{"raw", Json{{"verdict", "on_track"}, {"reason", "進んでいる"}, {"acceptance", Json::array()}}}}}, {"extract", Json{{"error", "AI が使えません"}}}, {"journal", "ok"},
		{"sections", Json::array()}, {"enabled", true}};
	Json calls = Json::array();
	FakeDiscord discord;
	org::Store store{prepared(files->open()), integer_columns()};
	org::Store reader{files->open(), integer_columns()};
	Service service{store, {[this] { return now; }, [this] { return "id-" + std::to_string(++ids); }}, make_ports()};
	bool soon = false;
	std::unique_ptr<DiscordSurface> surface;

	static lapilli::sqlite::Database prepared(lapilli::sqlite::Database db) {
		ensure_schema(db);
		return db;
	}
	std::optional<JournalResult> journal_failure() const {
		if (ports.at("journal") == "ok") return std::nullopt;
		JournalResult out;
		out.kind = ports.at("journal") == "unknown" ? JournalResult::Kind::unknown : JournalResult::Kind::rejected;
		out.error = "memoria " + str(ports, "journal");
		return out;
	}
	Ports make_ports() {
		Ports out = other_ports();
		if (!nexus) return out;
		out.delegate = nexus->ledger.get();
		out.extract = [this](const std::string& key, const std::string& text) { return extract_goal(*nexus->ledger, key, text); };
		out.judge = [this](const std::string& key, const JudgeInput& in) { return judge_progress(*nexus->ledger, key, in); };
		out.evidence = [](const Goal&, std::int64_t, const GitLog* git) {
			LAPILLI_CHECK(git != nullptr);
			Evidence found;
			if (git->ok) found.items = parse_commit_log(git->out);
			else found.unavailable = {"git"};
			return found;
		};
		return out;
	}
	Ports other_ports() {
		Ports out;
		out.extract = [this](const std::string&, const std::string& text) {
			calls.push_back(Json{{"extract", text}});
			const auto error = org::text_of(ports.at("extract"), "error");
			return error ? ExtractionResult{std::nullopt, *error} : ExtractionResult{extracted_from(ports.at("extract")), ""};
		};
		out.judge = [this](const std::string&, const JudgeInput& in) {
			calls.push_back(Json{{"judge", Json{{"goalText", in.goal_text}, {"acceptance", in.acceptance}, {"evidence", in.evidence.items.size()}, {"elapsedMinutes", in.elapsed_minutes}, {"remainingMinutes", in.remaining_minutes}}}});
			const auto error = org::text_of(ports.at("judge"), "error");
			return error ? JudgeResult{std::nullopt, *error} : JudgeResult{ports.at("judge").at("raw"), ""};
		};
		out.journal.put_diary = [this](const std::string& date, const std::string& title, const std::string& markdown) {
			calls.push_back(Json{{"diary", date}, {"title", title}, {"markdown", markdown}});
			if (const auto failed = journal_failure()) return *failed;
			ports["sections"].push_back(date);
			JournalResult result;
			result.url = "http://m/diary";
			return result;
		};
		out.journal.check_diary = [this](const std::string& date) {
			calls.push_back(Json{{"check", date}});
			JournalResult result;
			const auto& sections = ports.at("sections");
			result.exists = std::find(sections.begin(), sections.end(), Json(date)) != sections.end();
			return result;
		};
		out.journal.create_note = [this](const std::string& date, const std::string&, const std::string&) {
			calls.push_back(Json{{"note", std::string(kJournalSource) + ":" + date}});
			if (const auto failed = journal_failure()) return *failed;
			JournalResult result;
			result.note_id = "n1";
			result.url = "http://m/note";
			return result;
		};
		out.evidence = [this](const Goal&, std::int64_t, const GitLog*) {
			if (ports.at("evidence").is_null()) throw std::runtime_error("down");
			return evidence_from(ports.at("evidence"));
		};
		out.project = [](const std::string& name) { return name == "Cc" || name == "Concordia" ? std::optional(ProjectTarget{"Concordia", "/w/cc"}) : std::nullopt; };
		out.config = [] { return Config{}; };
		return out;
	}

	explicit Scenario(FakeNexus* fake = nullptr, std::shared_ptr<TempDb> kept = std::make_shared<TempDb>()) : files(std::move(kept)), nexus(fake) {
		discord.state = Json{{"saved", nullptr}, {"channels", Json::array({Json{{"id", "100000000000000070"}, {"type", 0}, {"name", "雑談"}, {"topic", nullptr}, {"parent_id", nullptr}},
			Json{{"id", "100000000000000071"}, {"type", 0}, {"name", "デイリーゴール"}, {"topic", "古い説明"}, {"parent_id", "100000000000000090"}}})}, {"messages", Json::array()}, {"threads", Json::array()}};
		DiscordDeps deps;
		deps.rest = std::make_shared<const notify::DiscordRest>(notify::DiscordRestConfig{.api_base = std::string(notify::kDiscordApiBase), .token = "token"},
			[this](const lapilli::http::ClientRequest& request) { return discord.handle(request); }, [](std::chrono::milliseconds) {});
		deps.guild_id = kGuild;
		deps.service = &service;
		deps.saved_channel = [this] { return org::text_of(discord.state, "saved"); };
		deps.save_channel = [this](const std::string& id) { discord.state["saved"] = id; };
		deps.role_of = [](const std::string& id) { return id == kBoss ? std::optional(staff::StaffRole::manager) : std::nullopt; };
		deps.enabled = [this] { return ports.at("enabled") == true; };
		deps.now_ms = [this] { return now; };
		deps.deliver_soon = [this] { soon = true; };
		deps.log = [](const std::string&) {};
		surface = std::make_unique<DiscordSurface>(std::move(deps));
	}

	Json act(const Json& step) {
		const auto op = str(step, "op");
		if (op == "tick") service.tick(now);
		if (op == "deliver") surface->deliver();
		if (op == "message") return say(step);
		if (op == "press") return press(step);
		if (op == "get") return get(step);
		return nullptr;
	}
	Json say(const Json& step) {
		const Json data{{"id", step.at("id")}, {"guild_id", kGuild}, {"channel_id", step.at("channel")}, {"content", step.at("content")}, {"type", step.at("system") == true ? 6 : 0},
			{"author", Json{{"id", step.at("user")}, {"bot", step.at("bot")}}}, {"webhook_id", step.at("webhook")}};
		std::optional<Message> message;
		const bool taken = surface->takes(data, step.at("edited") == true, org::text_of(step, "parent"), message);
		if (message) surface->on_message(*message);
		return Json{{"taken", taken}};
	}
	Json press(const Json& step) {
		Json shown{{"text", nullptr}, {"deferred", false}};
		notify::ComponentInteraction c;
		c.custom_id = str(step, "custom");
		c.user_id = str(step, "user");
		c.guild_id = str(step, "guild");
		c.channel_id = str(discord.state, "saved");
		c.component_type = 2;
		notify::ComponentResponder responder;
		responder.callback = [&](const notify::ComponentInteraction&, const Json& body) {
			LAPILLI_CHECK(body.at("data").at("flags") == 64);
			if (body.at("type") == 5) shown["deferred"] = true;
			else shown["text"] = body.at("data").at("content");
		};
		responder.edit_original = [&](const notify::ComponentInteraction&, const Json& body) { shown["text"] = body.at("content"); };
		LAPILLI_CHECK(surface->press(c, responder));
		if (std::exchange(soon, false)) surface->deliver();
		return shown;
	}
	Json get(const Json& step) {
		lapilli::http::ServerRequest request;
		request.method = "GET";
		request.remote_address = "127.0.0.1";
		const auto target = str(step, "target");
		const auto mark = target.find('?');
		const auto path = target.substr(0, mark);
		request.path = "/v1/daily-goals" + (path == "/" ? "" : path);
		if (mark != std::string::npos) request.query = target.substr(mark + 1);
		for (const auto& [name, value] : step.at("headers").items()) request.headers.emplace_back(name, value.get<std::string>());
		const auto response = http::handle_daily_goals({&service, [this] { return ports.at("enabled") == true; }}, request, {}).value();
		auto body = lapilli::json::parse(response.body);
		return Json{{"status", response.status}, {"body", body}};
	}
	Json rows(const std::string& table) {
		const std::vector<std::string> more = table == "daily_goal_timeline" ? std::vector<std::string>{"id"} : std::vector<std::string>{};
		Json out = Json::array();
		for (auto row : reader.read([&](org::Tx& tx) { return tx.query("SELECT * FROM " + table + " ORDER BY rowid", {}, more); })) {
			if (row.contains("last_error")) row["last_error"] = !row.at("last_error").is_null();
			out.push_back(row);
		}
		return out;
	}
};

//変わった行を、頭の列 (主キー) で当てる
void merge(Json& rows, const Json& changed) {
	const auto key = [](const Json& row) { return row.begin().value(); };
	for (const auto& row : changed) {
		const auto found = std::find_if(rows.begin(), rows.end(), [&](const Json& old) { return key(old) == key(row); });
		if (found == rows.end()) rows.push_back(row);
		else *found = row;
	}
}

//失敗の文は違うので、断りの文を除く
Json plain_answer(Json answer) {
	if (answer.is_object() && answer.contains("body")) {
		auto& body = answer["body"];
		if (body.contains("card") && body.at("card").is_object()) body["card"]["lastError"] = !body.at("card").at("lastError").is_null();
		if (body.contains("alerts")) {
			for (auto& row : body["alerts"]) row["lastError"] = !row.at("lastError").is_null();
		}
	}
	return answer;
}

} // namespace

LAPILLI_TEST("判断と文面は TS 版と同じ") {
	std::size_t checked = 0;
	for (const auto& entry : fixture().at("cases")) {
		const auto fn = entry.at("fn").get<std::string>();
		const auto& args = entry.at("args");
		auto got = time_case(fn, args);
		if (!got) got = judgment_case(fn, args);
		if (!got) got = text_case(fn, args);
		if (!got) got = reading_case(fn, args);
		LAPILLI_CHECK(same(*got, expected_of(entry), fn + " " + args.dump().substr(0, 300)));
		++checked;
	}
	LAPILLI_CHECK(checked > 400);
}

LAPILLI_TEST("origin の分からない repo は PR も Revisor も未取得にし、旧方式のゴールは commit を未取得にする") {
	EvidencePorts ports;
	ports.git = [](const std::string&, const std::vector<std::string>&) { return std::string(); };
	ports.repo_origin = [](const std::string&) { return std::optional<std::string>(); };
	ports.prs_by_session = [](const std::string& id) { return std::vector<EvidencePr>{{"o/r", 1, "merged", "none", 5, id}}; };
	Goal goal;
	LAPILLI_CHECK(same(to_json(collect_evidence(ports, goal, 0)).at("unavailable"), Json::array({"pr_records", "revisor"}), "no origin"));
	goal.session_id = "s-old";
	const auto legacy = collect_evidence(ports, goal, 0);
	LAPILLI_CHECK(same(to_json(legacy).at("unavailable"), Json::array({"git", "revisor"}), "session"));
	LAPILLI_CHECK_EQ(legacy.items.at(0).key, std::string("pr:o/r#1:merged"));
}

LAPILLI_TEST("Memoria への要求と結果の分け方は TS 版と同じ") {
	for (const auto& entry : fixture().at("journal")) {
		const auto& answer = entry.at("answer");
		Json sent;
		const auto journal = memoria_journal("http://127.0.0.1:5180//", [&](const lapilli::http::ClientRequest& request) {
			sent = Json{{"method", request.method}, {"url", request.url}, {"body", request.body.empty() ? Json(nullptr) : lapilli::json::parse(request.body)}};
			if (answer.is_null()) throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::connect, "secret");
			lapilli::http::ClientResponse out;
			out.status = answer.at("status").get<int>();
			out.body = answer.at("body").dump();
			return out;
		});
		const auto op = str(entry, "op");
		const auto result = op == "put" ? journal.put_diary("2026-10-10", "題", "# 本文") : op == "check" ? journal.check_diary("2026-10-10") : journal.create_note("2026-10-10", "題", "# 本文");
		const char* kind = result.kind == JournalResult::Kind::ok ? "ok" : result.kind == JournalResult::Kind::rejected ? "rejected" : "unknown";
		LAPILLI_CHECK(same(sent, entry.at("sent"), "sent " + op));
		LAPILLI_CHECK(same(Json{{"kind", kind}, {"exists", result.exists}, {"id", result.note_id && !result.note_id->empty() ? Json(*result.note_id) : Json(nullptr)}, {"url", org::or_null(result.url)}},
			entry.at("result"), "result " + op + " " + answer.dump()));
		LAPILLI_CHECK(result.error.find("secret") == std::string::npos);
	}
}

LAPILLI_TEST("投稿・確認・知らせ・締切・まとめ・口の手順は、表と Discord の様子まで TS 版と同じ") {
	Scenario s;
	Json want = Json::object();	//今あるはずの行
	for (const auto& [table, columns] : s.data.at("columns").items()) want[table] = Json::array();
	std::size_t index = 0;
	for (const auto& step : s.data.at("steps")) {
		const auto name = "step " + std::to_string(index++);
		if (step.contains("ports")) {
			for (const auto& [key, value] : step.at("ports").items()) s.ports[key] = value;
			continue;
		}
		if (step.contains("sql")) {
			s.reader.write([&](org::Tx& tx) { return tx.exec(step.at("sql").get<std::string>()); });
			continue;
		}
		s.now = step.at("at").get<std::int64_t>();
		s.discord.fail = step.value("fail", Json::object());
		const auto label = name + " " + str(step, "op");
		LAPILLI_CHECK(same(plain_answer(s.act(step)), plain_answer(step.at("answer")), label + " answer"));
		LAPILLI_CHECK(same(std::exchange(s.calls, Json::array()), step.at("calls"), label + " calls"));
		LAPILLI_CHECK(same(s.discord.state.at("saved"), step.at("saved"), label + " saved"));
		for (const auto& [list, rows] : step.at("changed").items()) merge(want[list], rows);
		for (const auto& [list, rows] : want.items()) LAPILLI_CHECK(same(s.discord.state.contains(list) ? s.discord.state.at(list) : s.rows(list), rows, label + " " + list));
	}
}

namespace {

constexpr const char* kChannel = "100000000000000071";
constexpr const char* kUser = "100000000000000001";

//考える仕事を委託しているとき。環境の役は FakeNexus
struct Delegated {
	FakeNexus nexus;
	std::unique_ptr<Scenario> s;
	std::string date;
	std::int64_t deadline = 0;

	Delegated() {
		date = business_date_of(nexus.now, Config{}.boundary);
		deadline = deadline_of(date, Config{}.boundary);
		start(std::make_shared<TempDb>());
		at(deadline - 20 * 60 * 60'000);
		s->surface->deliver();	//チャンネルを用意する
	}
	void start(std::shared_ptr<TempDb> files) {
		s = std::make_unique<Scenario>(&nexus, std::move(files));
		s->discord.state["saved"] = "100000000000000071";
	}
	void at(std::int64_t now) { s->now = nexus.now = now; }
	void later(std::int64_t ms) { at(s->now + ms); }
	void restart() {
		auto before = std::move(s);
		nexus.restart();
		start(before->files);
		s->discord.state = before->discord.state;
		s->discord.next_id = before->discord.next_id;
		s->now = before->now;
		s->service.restore_checkpoints();
		s->surface->restore();
	}
	void say(const std::string& id, const std::string& channel, const std::string& text, const std::optional<std::string>& parent = std::nullopt) { s->surface->on_message({id, channel, parent, text, kUser, false}); }
	std::string last_said() { return str(s->discord.state.at("messages").back(), "content"); }
	std::string timeline(const std::string& goal_id) { return s->service.goals.timeline(goal_id).back().text; }
};

const std::string kFormatted = "プロジェクト: Cc\nゴール: 委託を通す\n受入条件:\n- 試験が通る";

} // namespace

LAPILLI_TEST("委託した読み取りは、待つ間も次の投稿を扱い、書式の返信ならすぐ登録する") {
	Delegated d;
	d.say("300000000000000001", kChannel, "今日は Cc の委託を通します");
	LAPILLI_CHECK(d.s->surface->waiting() && d.s->discord.state.at("messages").empty());
	d.say("300000000000000002", kChannel, kFormatted);	//前の読み取りを待たない
	LAPILLI_CHECK(d.last_said().starts_with("デイリーゴールとして登録しました") && d.s->service.goals.on_date(d.date).size() == 1);
	d.later(30'000);
	LAPILLI_CHECK(d.s->surface->advance());
	LAPILLI_CHECK(d.last_said().starts_with("読み取りを待っています。考える環境の空きを待っています。\nこのスレッドに書式で書けば"));
	const auto said = d.s->discord.state.at("messages").size();
	d.s->surface->advance();	//知らせは 1 回だけ
	LAPILLI_CHECK_EQ(d.s->discord.state.at("messages").size(), said);
	//同じ下書きのスレッドに書式で書くと、頼んだ読み取りはやめる
	d.say("300000000000000003", "300000000000000001", kFormatted, kChannel);
	LAPILLI_CHECK(d.last_said().starts_with("デイリーゴールとして登録しました") && !d.s->surface->waiting());
	LAPILLI_CHECK(!d.nexus.take() && d.s->service.drafts.waiting().empty() && d.s->service.goals.on_date(d.date).size() == 2);
}

LAPILLI_TEST("委託した読み取りは、受ける環境が無くても待ち、上げ直しても続け、締切で終える") {
	Delegated d;
	d.nexus.open = false;
	d.say("300000000000000001", kChannel, "プロジェクトは Cc、今日のゴールは委託を通すこと、受入条件は試験が通ること");
	d.later(30'000);
	d.s->surface->advance();
	LAPILLI_CHECK(d.last_said().starts_with("読み取りを待っています。考える仕事を受ける環境がつながるのを待っています。"));
	d.say("300000000000000002", "300000000000000001", "よろしく", kChannel);	//補足が届いたら、続けた本文で読み直す
	d.restart();
	d.nexus.open = true;
	LAPILLI_CHECK(d.s->surface->waiting() && d.s->surface->advance());
	const auto asked = d.nexus.take().value();
	LAPILLI_CHECK(str(asked, "feature") == "daily_goal_reading" && str(asked, "prompt").find("試験が通ること\n\nよろしく") != std::string::npos);
	const auto quote = [](const char* field, const char* text) { return Json{{"field", field}, {"quote", text}}; };
	LAPILLI_CHECK_EQ(d.nexus.answer_text(lapilli::json::stringify(Json{{"project", "Cc"}, {"goalText", "委託を通すこと"}, {"acceptance", Json::array({"試験が通ること"})}, {"permissions", Json{{"merge", false}, {"test", false}, {"service", false}, {"deploy", false}}},
		{"actioTaskIds", Json::array()}, {"quotes", Json::array({quote("project", "Cc"), quote("goalText", "委託を通すこと"), quote("acceptance.0", "試験が通ること")})}})), 200);
	LAPILLI_CHECK(!d.s->surface->advance() && d.last_said().starts_with("デイリーゴールとして登録しました"));
	LAPILLI_CHECK(!d.nexus.take());

	d.say("300000000000000004", kChannel, "明日はのんびり Cc を見ます");
	d.at(d.deadline + 60'000);
	LAPILLI_CHECK(!d.s->surface->advance() && d.last_said().find("締切を過ぎたため") != std::string::npos && !d.nexus.take());
}

LAPILLI_TEST("委託した判定は、git を環境に読ませてから頼む。次の確認までに来なければ捨てて頼み直す") {
	Delegated d;
	d.say("300000000000000001", kChannel, kFormatted);
	const auto goal = d.s->service.goals.on_date(d.date).at(0);
	auto& service = d.s->service;
	d.later(61 * 60'000);
	LAPILLI_CHECK_EQ(service.run_checkpoint(goal.id, d.s->now), std::string("waiting"));
	LAPILLI_CHECK(!d.nexus.take());	//証跡がそろうまで判定は頼まない
	const auto read = d.nexus.take_read("git-log").value();
	LAPILLI_CHECK(read.at("params") == (Json{{"repo", goal.repo_path}, {"since", goal.confirmed_at}}) && !read.contains("prompt"));
	const std::string sha(40, 'a');
	LAPILLI_CHECK_EQ(d.nexus.answer(Json{{"model", ""}, {"usage", nullptr}, {"text", lapilli::json::stringify(Json{{"log", sha + "\t1798600000\t試験を直す\n"}})}}), 200);

	//ここで管制を上げ直しても、集めた証跡のまま同じ判定を待つ
	service.advance_checkpoints();
	d.restart();
	auto& again = d.s->service;
	again.advance_checkpoints();
	LAPILLI_CHECK(!d.nexus.take_read("git-log"));
	const auto asked = d.nexus.take().value();
	LAPILLI_CHECK(str(asked, "feature") == "daily_goal_judge" && str(asked, "prompt").find("試験を直す") != std::string::npos);
	d.later(6 * 60'000);
	again.advance_checkpoints();
	LAPILLI_CHECK(d.timeline(goal.id).starts_with("確認: まだ確認できていません。") && again.goals.checkpoints(goal.id).empty());
	LAPILLI_CHECK_EQ(d.nexus.answer_text(R"({"verdict":"on_track","reason":"進んでいる","acceptance":[]})"), 200);
	again.advance_checkpoints();
	LAPILLI_CHECK(again.goals.checkpoints(goal.id).back().kind == "judgment" && again.goals.judgings().empty());

	//受ける環境が無い: git は未取得、判定は待つ。次の確認の時刻に、古い分を捨てて新しい 1 つを頼む
	d.nexus.open = false;
	d.later(61 * 60'000);
	again.tick(d.s->now);
	again.advance_checkpoints();
	LAPILLI_CHECK_EQ(again.goals.checkpoints(goal.id).size(), std::size_t{1});
	d.later(61 * 60'000);
	again.tick(d.s->now);
	const auto failed = again.goals.checkpoints(goal.id).back();
	LAPILLI_CHECK(failed.kind == "judge_failed" && failed.evidence.unavailable == std::vector<std::string>{"git"} && again.alerts.by_goal(goal.id).empty());
	LAPILLI_CHECK_EQ(again.goals.judgings().size(), std::size_t{1});

	//人が止めたら、頼んだ判定もやめる
	d.nexus.open = true;
	again.advance_checkpoints();
	Actor owner;
	owner.user_id = kUser;
	(void)again.stop_by_human(goal.id, owner, d.s->now);
	again.advance_checkpoints();
	LAPILLI_CHECK(!d.nexus.take() && again.goals.judgings().empty());
}

LAPILLI_TEST("委託しているときの締切は、環境が git を読み終えるか、読めないと分かってから止める") {
	Delegated d;
	d.say("300000000000000001", kChannel, kFormatted);
	auto& service = d.s->service;
	const auto goal = service.goals.on_date(d.date).at(0);
	d.at(d.deadline + 60'000);
	service.tick(d.s->now);
	LAPILLI_CHECK(service.goals.find(goal.id)->active() && !d.nexus.take());	//締切の後に、新しい判定は始めない
	LAPILLI_CHECK(d.nexus.take_read("git-log").has_value());
	LAPILLI_CHECK_EQ(d.nexus.answer(Json{{"outcome", "failed"}, {"model", ""}, {"usage", nullptr}, {"reason", "not_allowed"}}), 200);
	d.later(60'000);
	service.tick(d.s->now);
	LAPILLI_CHECK_EQ(service.goals.find(goal.id)->status, std::string("deadline"));
	LAPILLI_CHECK(service.goals.checkpoints(goal.id).back().evidence.unavailable == std::vector<std::string>{"git"});
	LAPILLI_CHECK(service.days.find(d.date)->summary_markdown.has_value());
}

LAPILLI_TEST("表・後から足した列・索引は TS 版と同じ形") {
	const TempDb files;
	auto db = files.open();
	//足す前の列だけの表からでも同じになる
	db.exec("CREATE TABLE daily_goal_checkpoints (id TEXT PRIMARY KEY, goal_id TEXT NOT NULL, at INTEGER NOT NULL, kind TEXT NOT NULL, evidence TEXT NOT NULL,"
			"progress INTEGER NOT NULL DEFAULT 0, report TEXT, decision TEXT NOT NULL DEFAULT 'pending')");
	ensure_schema(db);
	ensure_schema(db);
	for (const auto& [table, columns] : fixture().at("columns").items()) {
		Json got = Json::array();
		auto stmt = db.prepare("SELECT name, type, \"notnull\", dflt_value, pk FROM pragma_table_info('" + table + "')");
		stmt.for_each([&](const lapilli::sqlite::Statement& row) {
			got.push_back(Json{{"name", row.column_text(0)}, {"type", row.column_text(1)}, {"notnull", row.column_int64(2)}, {"dflt_value", row.column_is_null(3) ? Json(nullptr) : Json(row.column_text(3))},
				{"pk", row.column_int64(4)}});
		});
		LAPILLI_CHECK(same(got, columns, table));
	}
	Json indexes = Json::array();
	auto stmt = db.prepare("SELECT name, sql FROM sqlite_master WHERE type = 'index' AND sql IS NOT NULL ORDER BY name");
	stmt.for_each([&](const lapilli::sqlite::Statement& row) { indexes.push_back(Json{{"name", row.column_text(0)}, {"sql", row.column_text(1)}}); });
	LAPILLI_CHECK(same(indexes, fixture().at("indexes"), "indexes"));
}
