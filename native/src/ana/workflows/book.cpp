// Domain: ana-engine
#include "ana/workflows/book.hpp"

#include <algorithm>

namespace concordia::ana::workflows {

namespace {

constexpr const char* kEntry = "workflow";
constexpr const char* kVersion = "workflow-version";
constexpr const char* kNameScope = "workflow.name";
constexpr std::int64_t kMaxWorkflows = 500;
constexpr std::int64_t kMaxVersions = 500;
constexpr std::size_t kMaxNameBytes = 144;	//画面の 48 文字

std::string version_id(const std::string& uid, std::int64_t rev) { return uid + "@" + std::to_string(rev); }

std::unexpected<Failure> fail(std::string code, std::string message, std::vector<ContractError> errors = {}) {
	return std::unexpected(Failure{std::move(code), std::move(message), std::move(errors)});
}

//前後の空白と ASCII の大文字・小文字だけを揃える。全角と半角は画面が揃えてから送る
std::string plain(std::string_view text) {
	const auto first = text.find_first_not_of(' ');
	if (first == std::string_view::npos) return {};
	std::string out(text.substr(first, text.find_last_not_of(' ') - first + 1));
	std::ranges::transform(out, out.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
	return out;
}
bool valid_name(const std::string& text) {
	return is_text(text) && text.size() <= kMaxNameBytes && !text.contains('/') && !plain(text).empty();
}

Json to_json(const Entry& entry) {
	return {{"uid", entry.uid}, {"project", entry.project}, {"group", entry.group}, {"title", entry.title}, {"latest", entry.latest}, {"active", entry.active},
		{"activeDigest", entry.active_digest}, {"createdBy", entry.created_by}, {"createdAt", entry.created_at}, {"updatedAt", entry.updated_at}, {"nextAt", entry.next_at},
		{"scheduledRun", entry.scheduled_run}, {"scheduleNote", entry.schedule_note}, {"names", entry.names}};
}
Entry entry_of(const Json& body) {
	return {body.at("uid"), body.at("project"), body.at("group"), body.at("title"), body.at("latest"), body.at("active"), body.at("activeDigest"), body.at("createdBy"),
		body.at("createdAt"), body.at("updatedAt"), body.at("nextAt"), body.at("scheduledRun"), body.at("scheduleNote"), body.at("names").get<std::vector<std::string>>()};
}
Json to_json(const VersionRecord& version) {
	return {{"uid", version.uid}, {"rev", version.rev}, {"group", version.group}, {"title", version.title}, {"flow", version.flow}, {"digest", version.digest}, {"by", version.by},
		{"at", version.at}};
}
VersionRecord version_of(const Json& body) {
	return {body.at("uid"), body.at("rev"), body.at("group"), body.at("title"), body.at("flow"), body.at("digest"), body.at("by"), body.at("at")};
}

std::optional<Entry> load_entry(LedgerTx& tx, const std::string& uid) {
	const auto body = tx.load(kEntry, uid);
	return body ? std::optional(entry_of(*body)) : std::nullopt;
}
std::optional<VersionRecord> load_version(LedgerTx& tx, const std::string& uid, std::int64_t rev) {
	const auto body = tx.load(kVersion, version_id(uid, rev));
	return body ? std::optional(version_of(*body)) : std::nullopt;
}
void save_entry(LedgerTx& tx, const std::string& tenant, const Entry& entry) {
	RecordKeys keys;
	for (const auto& name : entry.names) keys.unique.emplace_back(kNameScope, Json::array({tenant, entry.project, name}).dump());
	tx.save(kEntry, entry.uid, to_json(entry), keys);
}

} // namespace

void Book::note(LedgerTx& tx, const char* kind, const Entry& entry, std::int64_t rev, const std::string& by) const {
	tx.append({0, deps_.now(), {}, kind, {{"workflow", entry.uid}, {"project", entry.project}, {"rev", rev}, {"by", by}}});
}

std::vector<std::string> Book::restore() {
	const std::scoped_lock lock(change_);
	std::vector<std::string> problems;
	std::vector<VersionRecord> active;
	deps_.store.transact([&](LedgerTx& tx) {
		active.clear();
		problems.clear();
		for (const auto& body : tx.recent(kEntry, kMaxWorkflows)) {
			const auto entry = entry_of(body);
			if (entry.active == 0) continue;
			auto version = load_version(tx, entry.uid, entry.active);
			if (version && version->digest == entry.active_digest) active.push_back(std::move(*version));
			else problems.push_back(entry.uid + ": 動かす版の記録が無い");
		}
	});
	for (const auto& version : active) {
		auto flow = parse_flow(version.flow);
		if (flow && flow->digest == version.digest) deps_.engine.add_flow(std::move(*flow));
		else problems.push_back(version.uid + ": " + (flow ? "定義のダイジェストが合わない" : flow.error().text()));
	}
	look_ahead();
	return problems;
}

std::vector<Entry> Book::entries() {
	std::vector<Entry> out;
	deps_.store.transact([&out](LedgerTx& tx) {
		out.clear();
		for (const auto& body : tx.recent(kEntry, kMaxWorkflows)) out.push_back(entry_of(body));
	});
	std::ranges::sort(out, {}, [](const Entry& entry) { return std::tie(entry.project, entry.group, entry.title, entry.uid); });
	return out;
}

std::optional<Entry> Book::find(const std::string& uid) {
	std::optional<Entry> out;
	deps_.store.transact([&](LedgerTx& tx) { out = load_entry(tx, uid); });
	return out;
}

std::vector<VersionRecord> Book::versions(const std::string& uid) {
	std::vector<VersionRecord> out;
	deps_.store.transact([&](LedgerTx& tx) {
		out.clear();
		for (const auto& body : tx.find(kVersion, "workflow", uid)) out.push_back(version_of(body));
	});
	std::ranges::sort(out, std::ranges::greater{}, &VersionRecord::rev);
	return out;
}

std::optional<VersionRecord> Book::version(const std::string& uid, std::int64_t rev) {
	std::optional<VersionRecord> out;
	deps_.store.transact([&](LedgerTx& tx) { out = load_version(tx, uid, rev); });
	return out;
}

Booked<FlowDefinition> Book::compile(const Draft& draft, const std::string& uid, std::int64_t rev) {
	if (!valid_name(draft.group) || !valid_name(draft.title)) return fail("invalid", "グループと名前は、それぞれ 48 文字まで。「/」は使えない");
	ObjectReader r(draft.body, "body", {"inputs", "outputs", "texts", "initial", "states", "criteria", "once", "every"});
	Json start = {{"by", Json::array({"person"})}};
	if (r.has("once")) start["once"] = r.one_of("once", {"entity"});
	if (const Json* every = r.optional_member("every")) {
		start["by"].push_back("schedule");
		start["every"] = *every;
	}
	Json flow = {{"flow", uid}, {"rev", rev}, {"summary", draft.title}, {"start", std::move(start)}};
	if (const Json* outputs = r.optional_member("outputs")) flow["outputs"] = *outputs;
	if (const Json* texts = r.optional_member("texts")) flow["texts"] = *texts;
	for (const char* key : {"inputs", "initial", "states", "criteria"}) {
		if (const Json* part = r.member(key)) flow[key] = *part;
	}
	if (!r.ok()) return fail("invalid", "ワークフローの形が違う", {*r.error()});
	auto parsed = parse_flow(flow);
	if (!parsed) return fail("invalid", "ワークフローの形が違う", {parsed.error()});
	for (const auto& state : parsed->states) {
		if (state.ask && !state.version) return fail("invalid", "ワークフローの形が違う", {ContractError{"flow." + state.id + ".version", "使う部品の版が要る"}});
	}
	return std::move(*parsed);
}

Booked<VersionRecord> Book::save(const Draft& draft, const std::string& by) {
	const std::scoped_lock lock(change_);
	const bool fresh = draft.uid.empty();
	const auto uid = fresh ? deps_.new_id("wf") : draft.uid;
	auto flow = compile(draft, uid, fresh ? 1 : draft.base_rev + 1);
	if (!flow) return std::unexpected(std::move(flow.error()));
	const VersionRecord version{uid, flow->rev, draft.group, draft.title, flow->raw, flow->digest, by, deps_.now()};
	std::optional<Failure> refused;
	const auto write = [&](LedgerTx& tx) {
		refused.reset();
		auto entry = fresh ? std::optional(Entry{.uid = uid, .project = draft.project, .group = {}, .title = {}, .active_digest = {}, .created_by = by, .created_at = version.at, .scheduled_run = {}, .schedule_note = {}, .names = {}}) : load_entry(tx, uid);
		if (!entry || entry->project != draft.project) refused = Failure{"not-found", "このプロジェクトにワークフローが無い", {}};
		else if (entry->latest != draft.base_rev) refused = Failure{"conflict", "ほかの画面が先に v" + std::to_string(entry->latest) + " を保存している", {}};
		else if (version.rev > kMaxVersions) refused = Failure{"limit", "1 つのワークフローに残せる版の数の上限に達した", {}};
		else if (fresh && tx.recent(kEntry, kMaxWorkflows).size() >= kMaxWorkflows) refused = Failure{"limit", "ワークフローの数の上限に達した", {}};
		if (refused) return;
		entry->group = draft.group;
		entry->title = draft.title;
		entry->latest = version.rev;
		entry->updated_at = version.at;
		auto name = plain(draft.group) + "/" + plain(draft.title);
		if (!std::ranges::contains(entry->names, name)) entry->names.push_back(std::move(name));
		save_entry(tx, deps_.tenant, *entry);
		tx.save(kVersion, version_id(uid, version.rev), to_json(version), {{}, {{"workflow", uid}}});
		note(tx, "workflow.saved", *entry, version.rev, by);
	};
	try {
		deps_.store.transact(write);
	} catch (const UniqueConflict&) {
		return fail("name-taken", "同じグループに、この名前のワークフローがある (前の名前も使えない)");
	}
	if (refused) return std::unexpected(std::move(*refused));
	return version;
}

Booked<Entry> Book::activate(const std::string& uid, std::int64_t rev, const std::string& digest, const std::string& by) {
	const std::scoped_lock lock(change_);
	const auto entry = find(uid);
	const auto kept = version(uid, rev);
	if (!entry || !kept) return fail("not-found", "この版は保存されていない");
	if (kept->digest != digest) return fail("conflict", "確かめた版と中身が違う");
	auto flow = parse_flow(kept->flow);
	if (!flow || flow->digest != digest) return fail("invalid", "保存した版を読めない", flow ? std::vector<ContractError>{} : std::vector{flow.error()});
	if (auto errors = deps_.engine.check(entry->project, *flow); !errors.empty()) return fail("unready", "今つながっているサービスと許可では動かせない", std::move(errors));
	if (flow->every && !deps_.schedules) return fail("unready", "周期で始めることは、まだ開いていない", {ContractError{"flow.start.every", "周期で始めることは、まだ開いていない"}});
	std::optional<Entry> out;
	deps_.store.transact([&](LedgerTx& tx) {
		out = load_entry(tx, uid);
		out->next_at = flow->every ? deps_.now() + flow->every->ms : 0;
		out->schedule_note.clear();
		out->active = rev;
		out->active_digest = digest;
		out->updated_at = deps_.now();
		save_entry(tx, deps_.tenant, *out);
		note(tx, "workflow.activated", *out, rev, by);
	});
	deps_.engine.add_flow(std::move(*flow));
	look_ahead();
	return std::move(*out);
}

Booked<Entry> Book::stop(const std::string& uid, const std::string& by) {
	const std::scoped_lock lock(change_);
	std::optional<Entry> out;
	//先にエンジンから外す。台帳に書けなければ、次の起動で戻る (止めたと答えていない)
	if (!find(uid)) return fail("not-found", "ワークフローが無い");
	deps_.engine.remove_flow(uid);
	deps_.store.transact([&](LedgerTx& tx) {
		out = load_entry(tx, uid);
		const auto rev = std::exchange(out->active, 0);
		out->active_digest.clear();
		out->next_at = 0;
		out->updated_at = deps_.now();
		save_entry(tx, deps_.tenant, *out);
		if (rev != 0) note(tx, "workflow.stopped", *out, rev, by);
	});
	return std::move(*out);
}

void Book::look_ahead() {
	next_turn_ = 0;
	if (!deps_.schedules) return;
	for (const auto& entry : entries()) {
		if (entry.next_at != 0 && (next_turn_ == 0 || entry.next_at < next_turn_)) next_turn_ = entry.next_at;
	}
}

void Book::tick() {
	const std::scoped_lock lock(change_);
	if (next_turn_ == 0 || deps_.now() < next_turn_) return;
	for (auto& entry : entries()) {
		if (entry.next_at != 0 && entry.next_at <= deps_.now()) turn(std::move(entry));
	}
	look_ahead();
}

void Book::turn(Entry entry) {
	const auto kept = version(entry.uid, entry.active);
	const auto flow = kept ? parse_flow(kept->flow) : std::unexpected(ContractError{"flow", "動かす版の記録が無い"});
	if (!flow || !flow->every) return;	//restore が、読めない版として知らせている
	//止まっていた間の回は、いちばん新しい 1 回だけにする
	const auto at = entry.next_at + (deps_.now() - entry.next_at) / flow->every->ms * flow->every->ms;
	bool busy = false;
	deps_.store.transact([&](LedgerTx& tx) {
		const auto before = entry.scheduled_run.empty() ? std::nullopt : ledger::run(tx, entry.scheduled_run);
		busy = before && !is_terminal(before->status);
	});
	if (busy) entry.schedule_note = "前の回がまだ終わっていないので、始めなかった";
	else {
		StartRequest request;
		request.project = entry.project;
		request.flow = entry.uid;
		request.flow_digest = entry.active_digest;
		//始めた後、下の記録の前に落ちても、同じ回は 1 件にしかならない
		request.start_key = "every-" + std::to_string(entry.active) + "-" + std::to_string(at);
		request.by = "schedule";
		request.title = entry.group + "/" + entry.title;
		request.inputs = flow->every->inputs;
		const auto started = deps_.engine.start(request);
		if (started) entry.scheduled_run = started->run.id;
		entry.schedule_note = started ? "" : started.error().message;
		if (!started) {
			for (const auto& error : started.error().errors) entry.schedule_note += "\n" + error.text();
		}
	}
	entry.next_at = at + flow->every->ms;
	deps_.store.transact([&](LedgerTx& tx) {
		save_entry(tx, deps_.tenant, entry);
		if (!entry.schedule_note.empty()) note(tx, "workflow.skipped", entry, entry.active, "schedule");
	});
}

} // namespace concordia::ana::workflows
