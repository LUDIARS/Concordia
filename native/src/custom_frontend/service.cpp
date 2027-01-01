// Domain: custom-frontend
// @implements SPEC-CC-CUSTOM-FRONTEND-SERVICE
#include "custom_frontend/service.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <set>

namespace concordia::custom_frontend {

namespace {

constexpr std::size_t kMaxKey = 40;
constexpr std::size_t kMaxPage = 60;
constexpr std::size_t kMaxRequestId = 100;
constexpr std::size_t kMaxBuckets = 2'000;
constexpr const char* kNameLetters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";

std::string text(const Json& object, const char* name) {
	const auto it = object.find(name);
	return it == object.end() || !it->is_string() ? std::string() : it->get<std::string>();
}
//行っている間だけ、操作の名を集まりに置いておく
class Turn {
public:
	Turn(std::mutex& mutex, std::set<std::string>& acting, std::string name) : mutex_(mutex), acting_(acting), name_(std::move(name)) {}
	~Turn() {
		const std::lock_guard lock(mutex_);
		acting_.erase(name_);
	}
	Turn(const Turn&) = delete;
	Turn& operator=(const Turn&) = delete;

private:
	std::mutex& mutex_;
	std::set<std::string>& acting_;
	const std::string name_;
};

bool plain_name(const std::string& value, std::size_t max) { return !value.empty() && value.size() <= max && value.find_first_not_of(kNameLetters) == std::string::npos; }

//input は省ける。省いた物は {} と同じ
std::optional<Json> input_of(const FrontOperation& operation, const Json& ask, std::string& error) {
	const auto input = ask.value("input", Json::object());
	return interfaces::checked_input(operation.fields, &input, error);
}

//知らない欄のある頼みは断る (打ち間違いに気付けるように)
bool only(const Json& object, std::initializer_list<std::string_view> names) {
	return object.is_object() && std::ranges::all_of(object.items(), [&](const auto& item) { return std::ranges::find(names, item.key()) != names.end(); });
}

//登録した種類のとおりの道から来たか。relay はサーバ側から来るので、ブラウザの発信元が付いていれば別の物
bool right_route(const Caller& caller, const App& app) {
	if (caller.pass.connector()) return app.kind == Kind::artifact;
	return caller.pass.client == app.id && app.kind != Kind::artifact && caller.origin == (app.kind == Kind::site ? app.origin : std::string());
}

Json limits() {
	return {{"readsPerSync", kMaxReads}, {"burst", kBurst}, {"perSecond", kPerSecond}, {"bodyBytes", kMaxBody}, {"answerBytes", kMaxAnswer}, {"idleMs", kIdleMs}};
}

Json draft_json(const Draft& draft) {
	Json out{{"id", draft.id}, {"state", draft.state}, {"problems", draft.problems}, {"title", draft.body.value("title", Json(nullptr))}, {"group", draft.body.value("group", Json(nullptr))}, {"project", draft.body.value("project", Json(nullptr))},
		{"createdAt", shared::format_iso_ms(draft.created_at)}};
	if (!draft.uid.empty()) out.update({{"uid", draft.uid}, {"rev", draft.rev}});
	return out;
}

} // namespace

Json Service::meta() { return {{"contract", kContract}, {"contracts", Json::array({kContract})}, {"limits", limits()}, {"pollMs", kPollMs}}; }

std::int64_t Service::throttled(const std::string& connection, double cost) {
	const auto now = options_.now_ms();
	const std::lock_guard lock(mutex_);
	if (buckets_.size() > kMaxBuckets) std::erase_if(buckets_, [&](const auto& item) { return now - item.second.filled_at > kIdleMs; });
	auto& bucket = buckets_[connection];
	if (bucket.filled_at != 0) bucket.left = std::min(kBurst, bucket.left + (static_cast<double>(std::max<std::int64_t>(0, now - bucket.filled_at)) * kPerSecond / 1000));
	bucket.filled_at = now;
	if (bucket.left >= cost) {
		bucket.left -= cost;
		return 0;
	}
	return std::max<std::int64_t>(1000, static_cast<std::int64_t>((cost - bucket.left) / kPerSecond * 1000));
}

Answer Service::connect(const Caller& caller, const Json& ask) {
	if (!only(ask, {"contract", "app", "page"})) return refused(400, "invalid_body");
	if (text(ask, "contract") != kContract) {
		auto out = refused(409, "contract_not_supported", "画面の契約の版が合わない。画面を作り直すか、対応する版でつなぐ");
		out.body["contracts"] = Json::array({kContract});
		return out;
	}
	//つなぐ前の回数は、資格ごとに数える
	if (const auto wait = throttled("pass:" + caller.pass.id, 1); wait > 0) {
		auto out = refused(429, "too_fast");
		out.body["retryAfterMs"] = wait;
		return out;
	}
	const auto app = book_.app(text(ask, "app"));
	//使えない人には、登録があるかどうかも言わない
	if (!app || !app->usable_by(caller.pass.user)) return refused(404, "front_not_registered", "この画面は登録されていないか、あなたには使えない");
	if (!right_route(caller, *app)) return refused(403, "wrong_route", "登録した種類・発信元と違う所から来た");
	if (app->state == AppState::waiting) return refused(403, "front_waiting", "管理者の承認を待っている");
	if (app->state == AppState::stopped) return refused(403, "front_stopped", "管理者が止めた画面");
	const auto page = text(ask, "page");
	if (lapilli::text::js_length(page) > kMaxPage) return refused(400, "invalid_body");
	const auto opened = book_.connect(*app, caller.pass, page);
	if (options_.log) options_.log("front: " + app->id + " is connected (" + kind_name(app->kind) + ")");
	Json reads = Json::array();
	Json writes = Json::array();
	for (const auto& operation : front_operations()) {
		if (allows(app->grants, operation)) (operation.writes ? writes : reads).push_back(operation.name);
	}
	return {200, Json{{"contract", kContract}, {"connection", opened.connection.id}, {"session", opened.session}, {"app", {{"id", app->id}, {"name", app->name}, {"kind", kind_name(app->kind)}}}, {"user", caller.pass.user},
		{"reads", reads}, {"writes", writes}, {"limits", limits()}, {"nextInMs", kPollMs}, {"screens", options_.screens_url}, {"now", options_.now_ms()}}};
}

std::expected<Service::Found, Answer> Service::enter(const Caller& caller, const Json& ask, double cost) {
	const auto connection = book_.find(text(ask, "session"), caller.pass.id);
	if (!connection) return std::unexpected(refused(409, "not_connected", "接続が無いか、終わっている。connect からやり直す"));
	const auto app = book_.app(connection->app);
	if (!app || app->state != AppState::approved || !app->usable_by(caller.pass.user) || !right_route(caller, *app)) return std::unexpected(refused(403, "front_stopped"));
	if (const auto wait = throttled(connection->id, cost); wait > 0) {
		auto out = refused(429, "too_fast", "続けて呼び過ぎた");
		out.body["retryAfterMs"] = wait;
		return std::unexpected(std::move(out));
	}
	return Found{*app, *connection};
}

std::expected<std::vector<Watch::Item>, Answer> Service::items_of(const App& app, const Json& ask) {
	const auto wrong = [](std::string message) { return std::unexpected(refused(400, "invalid_body", message)); };
	const auto reads = ask.find("reads");
	if (reads == ask.end() || !reads->is_array() || reads->empty() || reads->size() > kMaxReads) return wrong("reads は 1 から " + std::to_string(kMaxReads) + " 件");
	const auto known = ask.value("known", Json::object());
	if (!known.is_object()) return wrong("known は {key: 印}");
	std::vector<Watch::Item> out;
	std::set<std::string> keys;
	for (const auto& read : *reads) {
		if (!only(read, {"key", "op", "input"})) return wrong("reads の中は key・op・input だけ");
		Watch::Item item{.key = text(read, "key"), .operation = find_front_operation(text(read, "op")), .input = Json::object(), .mark = {}};
		if (!plain_name(item.key, kMaxKey) || !keys.insert(item.key).second) return wrong("key は英数字と - _ で、重ねない");
		if (item.operation == nullptr || item.operation->writes) return std::unexpected(refused(403, "operation_not_listed", "読む操作の一覧に無い: " + item.key));
		if (!allows(app.grants, *item.operation)) return std::unexpected(refused(403, "grant_missing", "許可に無い: " + item.operation->grant()));
		std::string error;
		auto input = input_of(*item.operation, read, error);
		if (!input) return wrong(item.key + ": " + error);
		item.input = std::move(*input);
		item.mark = text(known, item.key.c_str());
		out.push_back(std::move(item));
	}
	return out;
}

Seen Service::own_drafts(const Found& who) {
	Json drafts = Json::array();
	for (const auto& draft : book_.drafts(who.connection.user)) {
		if (draft.app == who.app.id) drafts.push_back(draft_json(draft));
	}
	const auto mark = lapilli::crypto::sha256_hex(lapilli::json::stringify(drafts)).substr(0, 32);
	return {.answer = {200, Json{{"drafts", std::move(drafts)}}}, .mark = mark, .at = options_.now_ms()};
}

Json Service::result(const Found& who, Watch::Item& item) {
	auto seen = item.operation->workflow == WorkflowVerb::drafts ? own_drafts(who) : reader_.read(who.app, who.connection.user, *item.operation, item.input);
	Json out{{"key", item.key}, {"mark", seen.mark}, {"at", seen.at}};
	if (seen.mark == item.mark) {
		out["state"] = "same";
		return out;
	}
	item.mark = seen.mark;
	const bool good = seen.answer.status >= 200 && seen.answer.status < 300;
	out["state"] = good ? "changed" : "failed";
	if (good) out["data"] = std::move(seen.answer.body);
	else out.update({{"status", seen.answer.status}, {"error", seen.answer.body.value("error", Json("failed"))}});
	return out;
}

Answer Service::sync(const Caller& caller, const Json& ask) {
	if (!only(ask, {"session", "reads", "known"})) return refused(400, "invalid_body");
	const auto who = enter(caller, ask, 1);
	if (!who) return who.error();
	auto items = items_of(who->app, ask);
	if (!items) return items.error();
	Json results = Json::array();
	for (auto& item : *items) results.push_back(result(*who, item));
	return {200, Json{{"results", results}, {"nextInMs", kPollMs}, {"now", options_.now_ms()}}};
}

std::expected<Watch, Answer> Service::watch(const Caller& caller, const Json& ask) {
	const auto who = enter(caller, ask, 1);
	if (!who) return std::unexpected(who.error());
	auto items = items_of(who->app, ask);
	if (!items) return std::unexpected(items.error());
	return Watch{.app = who->app, .connection = who->connection, .items = std::move(*items)};
}

Json Service::changes(Watch& watch) {
	Json out = Json::array();
	std::size_t bytes = 0;
	for (std::size_t seen = 0; seen < watch.items.size() && bytes < kMaxPush; ++seen) {
		auto one = result({watch.app, watch.connection}, watch.items[watch.next]);
		watch.next = (watch.next + 1) % watch.items.size();
		if (one.at("state") == "same") continue;
		bytes += lapilli::json::stringify(one).size();
		out.push_back(std::move(one));
	}
	return out;
}

Answer Service::perform(const Found& who, const FrontOperation& operation, const Json& input) {
	if (operation.workflow != WorkflowVerb::draft) return reader_.write(who.app, who.connection.user, operation, input);
	//下書きは、今つながっている物と突き合わせてから置く。直す所があっても置ける (人が直して採用できる)
	const auto& port = reader_.workflows();
	if (!port.check) return refused(503, "workflows_not_open", "この Cc では、ワークフローの登録を開いていない");
	auto checked = port.check(who.connection.user, input.at("draft"));
	if (checked.status != 200) return checked;
	const auto problems = checked.body.value("problems", Json::array());
	const auto draft = book_.add_draft(who.connection, input.at("draft"), static_cast<std::int64_t>(problems.size()));
	if (!draft) return refused(429, draft.error(), "採用も見送りもされていない下書きが多すぎる");
	return {200, Json{{"draft", draft_json(*draft)}, {"problems", problems}, {"notices", checked.body.value("notices", Json::array())}, {"adoptAt", options_.screens_url + "/fronts"}}};
}

Answer Service::act(const Caller& caller, const Json& ask) {
	if (!only(ask, {"session", "requestId", "op", "input"})) return refused(400, "invalid_body");
	const auto who = enter(caller, ask, 1);
	if (!who) return who.error();
	const auto request_id = text(ask, "requestId");
	if (!plain_name(request_id, kMaxRequestId)) return refused(400, "invalid_body", "requestId は英数字と - _");
	const auto* operation = find_front_operation(text(ask, "op"));
	if (operation == nullptr || !operation->writes) return refused(403, "operation_not_listed", "行える操作の一覧に無い。人の権限が要る操作は、Cc の画面で行う");
	if (!allows(who->app.grants, *operation)) return refused(403, "grant_missing", "許可に無い: " + operation->grant());
	std::string error;
	const auto input = input_of(*operation, ask, error);
	if (!input) return refused(400, "invalid_body", error);
	const auto turn = who->connection.user + "\n" + who->app.id + "\n" + request_id;
	{
		const std::lock_guard lock(mutex_);
		if (!acting_.insert(turn).second) return refused(409, "in_progress", "同じ requestId の操作が、まだ終わっていない");
	}
	const Turn held(mutex_, acting_, turn);
	const auto unclear = [] { return refused(409, "unknown", "前の操作が届いたか分からない。一覧で確かめてから、新しい requestId で送る"); };
	const auto before = book_.begin_act(who->connection, request_id, operation->name, lapilli::crypto::sha256_hex(lapilli::json::stringify(*input)));
	switch (before.state) {
	case Book::Act::State::done: {
		auto again = before.answer;
		again.body["repeated"] = true;
		return again;
	}
	case Book::Act::State::unknown: return unclear();
	case Book::Act::State::different: return refused(409, "request_id_reused", "同じ requestId で、別の操作か別の中身が来た");
	case Book::Act::State::fresh: break;
	}
	//途中で落ちた物は、行われたか分からない。控えに答えを入れず、次に同じ requestId が来ても「分からない」と返す
	const auto failed = [&](const std::exception& failure) {
		if (options_.log) options_.log("front: act " + operation->name + " has no result: " + failure.what());
	};
	std::optional<Answer> answer;
	try {
		answer = perform(*who, *operation, *input);
	} catch (const std::exception& failure) {
		failed(failure);
	}
	reader_.forget(who->connection.user);
	if (!answer) return unclear();
	if (!answer->body.is_object()) answer->body = Json{{"result", std::move(answer->body)}};
	try {
		book_.finish_act(who->connection, request_id, *answer);
	} catch (const std::exception& failure) {
		failed(failure);	//行えた事は分かっているので、この回の答えはそのまま返す
	}
	return *answer;
}

Answer Service::close(const Caller& caller, const Json& ask) {
	if (!only(ask, {"session"})) return refused(400, "invalid_body");
	const auto connection = book_.find(text(ask, "session"), caller.pass.id);
	if (connection) (void)book_.disconnect(connection->id, "closed", caller.pass.user);
	return {200, Json{{"closed", connection.has_value()}}};
}

} // namespace concordia::custom_frontend
