// Domain: ana-engine
#include "ana/workflows/gates.hpp"

#include "ana/ledger/records.hpp"
#include "ana/workflows/required_gate.hpp"

#include <lapilli/crypto.hpp>

namespace concordia::ana::workflows {

namespace {

constexpr const char* kCandidate = "gate-candidate";
constexpr const char* kAttempt = "gate-attempt";
constexpr const char* kVerdict = "gate-verdict";
constexpr const char* kScope = "gate.scope";
constexpr const char* kOfAttempt = "gate.attempt";
constexpr std::int64_t kMaxCandidates = 200;
constexpr std::int64_t kMaxAttempts = 1000;
constexpr std::int64_t kMaxVerdicts = 1000;
constexpr std::size_t kMaxReportBytes = 65536;

std::string sha(const std::string& text) { return lapilli::crypto::sha256_hex(text); }
std::string attempt_id(const std::string& scope, std::int64_t number) { return scope + "-" + std::to_string(number); }

std::unexpected<Failure> fail(std::string code, std::string message, std::vector<ContractError> errors = {}) {
	return std::unexpected(Failure{std::move(code), std::move(message), std::move(errors)});
}

Json to_json(const GateAttempt& a) {
	return {{"id", a.id}, {"scope", a.scope}, {"number", a.number}, {"project", a.project}, {"candidate", a.candidate}, {"pin", a.pin}, {"fixed", a.fixed}, {"policy", a.policy},
		{"flow", a.flow}, {"flowDigest", a.flow_digest}, {"sequence", a.sequence}, {"event", a.event}, {"changed", a.changed}, {"replaced", a.replaced}, {"run", a.run},
		{"status", a.status}, {"report", a.report}, {"judgedAt", a.judged_at}, {"verdicts", a.verdicts}, {"by", a.by}, {"at", a.at}};
}
GateAttempt attempt_of(const Json& b) {
	return {b.at("id"), b.at("scope"), b.at("number"), b.at("project"), b.at("candidate"), b.at("pin"), b.at("fixed"), b.at("policy"), b.at("flow"), b.at("flowDigest"),
		b.at("sequence"), b.at("event"), b.at("changed"), b.at("replaced").get<std::vector<std::string>>(), b.at("run"), b.at("status"), b.at("report"), b.at("judgedAt"),
		b.at("verdicts"), b.at("by"), b.at("at")};
}
std::optional<GateAttempt> load(LedgerTx& tx, const std::string& id) {
	const auto body = tx.load(kAttempt, id);
	return body ? std::optional(attempt_of(*body)) : std::nullopt;
}
//候補の記録は、今の回の番号だけを持つ
std::optional<GateAttempt> current(LedgerTx& tx, const std::string& scope) {
	const auto body = tx.load(kCandidate, scope);
	return body ? load(tx, attempt_id(scope, body->at("attempt"))) : std::nullopt;
}
void save(LedgerTx& tx, const GateAttempt& a) { tx.save(kAttempt, a.id, to_json(a), {{}, {{kScope, a.scope}}}); }
void note(LedgerTx& tx, const char* kind, const GateAttempt& a, std::int64_t at, Json more) {
	Json body = {{"attempt", a.id}, {"project", a.project}, {"pin", a.pin}, {"sequence", a.sequence}};
	body.update(more);
	tx.append({0, at, a.run, kind, std::move(body)});
}

Json assignment(const std::string& project, const Entry& entry) { return {{"project", project}, {"flow", entry.uid}, {"flowDigest", entry.active_digest}}; }

} // namespace

std::optional<ContractError> gate_problem(const GateRule& rule, const std::string& path) {
	ObjectReader r(rule.policy, path, {"schema", "id", "revision", "issuer", "artifact", "events", "scope", "mandatory", "destination", "budget", "checks", "acceptance", "formalAcceptance", "merge"});
	(void)r.integer("schema", 1, 1);
	(void)r.id("id");
	(void)r.integer("revision", 1, kMaxSafeInteger);
	(void)r.id("issuer");
	(void)r.id("artifact");
	(void)r.one_of("scope", {"all-registered-producers"});
	(void)r.one_of("acceptance", {"all-passed-with-evidence"});
	(void)r.integer("budget", 1, kMaxSafeInteger);
	if (!r.boolean("mandatory")) r.fail("mandatory", "必須の検査だけを書ける");
	//検査の合格で検収やマージを許す決まりは、受けない
	if (r.boolean("formalAcceptance")) r.fail("formalAcceptance", "検査の合格を、正式な検収にはできない");
	if (r.boolean("merge")) r.fail("merge", "検査の合格を、マージの許可にはできない");
	if (const Json* events = r.array("events", 1, 16)) {
		for (const auto& event : *events) {
			if (!event.is_string() || !is_id(event.get_ref<const std::string&>())) r.fail("events", "知らせの名前が要る");
		}
	}
	std::set<std::string> ids;
	if (const Json* checks = r.array("checks", 1, 64)) {
		for (std::size_t i = 0; i < checks->size() && r.ok(); ++i) {
			ObjectReader c((*checks)[i], index_path(r.at("checks"), i), {"id", "kind", "target", "capability"});
			if (!ids.insert(c.id("id")).second) c.fail("id", "同じ検査が 2 つある");
			(void)c.one_of("kind", {"service", "worker"});
			(void)c.id("target");
			(void)c.id("capability");
			if (!c.ok()) r.adopt(*c.error());
		}
	}
	const Json* to = r.member("destination");
	if (to == nullptr) return r.error();
	ObjectReader d(*to, r.at("destination"), {"group", "title", "sheet", "inputs", "receiptStep"});
	Draft draft{rule.project, {}, 0, d.text("group"), d.text("title"), rule.definition};
	(void)d.optional_text("sheet");
	const auto receipt = d.id("receiptStep");
	const Json* inputs = d.member("inputs");
	if (!d.ok()) return d.error();
	const auto flow = Book::compile(draft, "wf-gate", 1);
	if (!flow) return flow.error().errors.empty() ? ContractError{d.at("group"), flow.error().message} : flow.error().errors.front();
	if (flow->state(receipt) == nullptr) d.fail("receiptStep", "検査に使うワークフローに無い段");
	if (!inputs->is_object()) d.fail("inputs", "入力の名前 → 値の名前の map が要る");
	else {
		for (const auto& [field, name] : inputs->items()) {
			if (!flow->inputs.contains(field) || !name.is_string()) d.fail("inputs", "検査に使うワークフローに無い入力: " + field);
		}
	}
	return d.ok() ? r.error() : d.error();
}

const GateRule* Gates::rule_of(const std::string& project, const Json& event) const {
	if (!event.is_object() || !event.contains("issuer") || !event.contains("artifact")) return nullptr;
	const auto found = std::ranges::find_if(deps_.rules, [&](const GateRule& rule) {
		return rule.project == project && rule.policy.at("issuer") == event.at("issuer") && rule.policy.at("artifact") == event.at("artifact");
	});
	return found == deps_.rules.end() ? nullptr : &*found;
}

std::optional<Entry> Gates::destination(const GateRule& rule) {
	const auto& to = rule.policy.at("destination");
	for (auto& entry : deps_.book.entries()) {
		//名前は探すためだけ。同じ物かは、動かす版の中身で確かめる
		if (entry.project != rule.project || entry.active == 0 || to.at("group") != entry.group || to.at("title") != entry.title) continue;
		const auto expected = Book::compile({rule.project, entry.uid, 0, entry.group, entry.title, rule.definition}, entry.uid, entry.active);
		if (expected && expected->digest == entry.active_digest) return std::move(entry);
	}
	return std::nullopt;
}

Booked<GateAttempt> Gates::accept(const std::string& project, const Json& event, const Person& by) {
	if (!by.verified || !deps_.roles(by.id, kOperatorRole, project)) return fail("forbidden", "この人は、このプロジェクトの必須の検査を始められない");
	const auto* rule = rule_of(project, event);
	if (rule == nullptr) return fail("invalid", "この通知に当たる必須の検査が無い");
	const auto entry = destination(*rule);
	if (!entry) return fail("unready", "検査に使うワークフローが止まっているか、設定した中身と違う");
	std::optional<required::Ticket> ticket;
	try {
		ticket = required::inspect(rule->policy, event, assignment(project, *entry), sha);
	} catch (const std::exception&) {	//形の違いの中身は、通知の側へ返さない
		return fail("invalid", "通知の形か、変更の一覧のダイジェストが違う");
	}
	std::optional<GateAttempt> out;
	std::optional<Failure> refused;
	deps_.store.transact([&](LedgerTx& tx) {
		out.reset();
		refused.reset();
		auto before = current(tx, ticket->scope);
		const auto now = deps_.now();
		if (before && (ticket->sequence < before->sequence || (ticket->sequence == before->sequence && ticket->pin != before->pin))) {
			refused = Failure{"stale", "通知が古いか、同じ番号で中身が違う", {}};
			return;
		}
		if (before && before->pin == ticket->pin) {
			if (ticket->sequence > before->sequence) {
				before->sequence = ticket->sequence;
				before->event = event.at("event");
				save(tx, *before);
				note(tx, "gate.noticed", *before, now, {{"event", before->event}});
			}
			out = std::move(before);
			return;
		}
		GateAttempt next;
		next.scope = ticket->scope;
		next.number = before ? before->number + 1 : 1;
		if (next.number > kMaxAttempts) {
			refused = Failure{"limit", "1 つの候補で検査できる回数の上限に達した", {}};
			return;
		}
		next.id = attempt_id(next.scope, next.number);
		next.project = project;
		next.candidate = event.at("candidate");
		next.pin = ticket->pin;
		next.fixed = ticket->fixed;
		next.policy = rule->policy;
		next.flow = entry->uid;
		next.flow_digest = entry->active_digest;
		next.sequence = ticket->sequence;
		next.event = event.at("event");
		next.changed = Json::array();
		next.by = by.id;
		next.at = now;
		if (before) {
			for (const char* key : {"head", "base", "manifest"}) {
				if (before->fixed.at(key) != next.fixed.at(key)) next.changed.push_back(key);
			}
			if (before->policy != next.policy) next.changed.push_back("policy");
			if (before->flow != next.flow || before->flow_digest != next.flow_digest) next.changed.push_back("workflow");
			next.replaced = before->replaced;
			if (!before->run.empty()) next.replaced.push_back(before->run);
		}
		save(tx, next);
		tx.save(kCandidate, next.scope, {{"scope", next.scope}, {"attempt", next.number}}, {});
		note(tx, "gate.accepted", next, now, {{"event", next.event}, {"changed", next.changed}, {"by", next.by}});
		out = std::move(next);
	});
	if (refused) return std::unexpected(std::move(*refused));
	return std::move(*out);
}

Booked<GateAttempt> Gates::start(const std::string& id, const Json& facts, const Person& by) {
	auto attempt = find(id);
	if (!attempt) return fail("not-found", "この検査の回は無い");
	if (!by.verified || !deps_.roles(by.id, kOperatorRole, attempt->project)) return fail("forbidden", "この人は、このプロジェクトの必須の検査を始められない");
	if (!attempt->run.empty()) return std::move(*attempt);
	if (latest_of(attempt->scope) != id) return fail("superseded", "候補が新しくなったので、この回は始めない");
	const auto& to = attempt->policy.at("destination");
	StartRequest request;
	request.project = attempt->project;
	request.flow = attempt->flow;
	request.flow_digest = attempt->flow_digest;
	request.start_key = "gate-" + sha(attempt->id);	//始めた後、下の記録の前に落ちても、同じ回は 1 件にしかならない
	request.person = by;
	request.title = to.at("title");
	for (const auto& [field, name] : to.at("inputs").items()) {
		const auto& key = name.get_ref<const std::string&>();
		const Json* value = attempt->fixed.contains(key) ? &attempt->fixed.at(key) : facts.is_object() && facts.contains(key) ? &facts.at(key) : nullptr;
		if (value == nullptr) return fail("invalid", "検査に要る値が無い: " + key);
		request.inputs[field] = *value;
	}
	const auto started = deps_.engine.start(request);
	if (!started) return fail(started.error().code, started.error().message, started.error().errors);
	deps_.store.transact([&](LedgerTx& tx) {
		attempt = load(tx, id);
		if (attempt->run == started->run.id) return;
		attempt->run = started->run.id;
		save(tx, *attempt);
		note(tx, "gate.started", *attempt, deps_.now(), {{"by", by.id}});
		//始めている間に候補が新しくなっていたら、新しい回から見えるようにする
		if (auto now = current(tx, attempt->scope); now && now->id != id && !std::ranges::contains(now->replaced, attempt->run)) {
			now->replaced.push_back(attempt->run);
			save(tx, *now);
		}
	});
	return std::move(*attempt);
}

Booked<GateAttempt> Gates::judge(const std::string& id, const Json& report) {
	const auto text = report.dump();
	if (text.size() > kMaxReportBytes) return fail("invalid", "検査の結果が大きすぎる");
	std::optional<GateAttempt> out;
	std::optional<Failure> refused;
	deps_.store.transact([&](LedgerTx& tx) {
		refused.reset();
		out = load(tx, id);
		if (!out) refused = Failure{"not-found", "この検査の回は無い", {}};
		else if (current(tx, out->scope)->id != id) refused = Failure{"superseded", "候補が新しくなったので、この回の判定は書けない", {}};
		if (refused) return;
		std::string status = "invalid";
		try {
			status = required::evaluate(out->policy, report, {out->scope, out->pin, {}, out->sequence, out->fixed});
		} catch (const std::exception&) {	//読めない結果は、合わない結果と同じ
			status = "invalid";
		}
		if (status == "invalid") {
			refused = Failure{"invalid", "検査の結果が、この候補か決まりに合わない", {}};
			return;
		}
		if (out->report == report) return;	//同じ結果の知らせ直し
		if (out->verdicts >= kMaxVerdicts) {
			refused = Failure{"limit", "1 回の検査に残せる判定の数の上限に達した", {}};
			return;
		}
		out->status = status;
		out->report = report;
		out->judged_at = deps_.now();
		++out->verdicts;
		save(tx, *out);
		tx.save(kVerdict, id + "-" + std::to_string(out->verdicts), {{"status", status}, {"reportDigest", sha(text)}, {"at", out->judged_at}}, {{}, {{kOfAttempt, id}}});
		note(tx, "gate.judged", *out, out->judged_at, {{"status", status}, {"report", sha(text)}});
	});
	if (refused) return std::unexpected(std::move(*refused));
	return std::move(*out);
}

std::optional<GateAttempt> Gates::find(const std::string& id) {
	std::optional<GateAttempt> out;
	deps_.store.transact([&](LedgerTx& tx) { out = load(tx, id); });
	return out;
}

std::string Gates::latest_of(const std::string& scope) {
	std::string out;
	deps_.store.transact([&](LedgerTx& tx) {
		const auto now = current(tx, scope);
		out = now ? now->id : "";
	});
	return out;
}

std::vector<GateAttempt> Gates::latest() {
	std::vector<GateAttempt> out;
	deps_.store.transact([&out](LedgerTx& tx) {
		out.clear();
		for (const auto& body : tx.recent(kCandidate, kMaxCandidates)) out.push_back(current(tx, body.at("scope")).value());
	});
	return out;
}

std::vector<GateAttempt> Gates::attempts(const std::string& scope) {
	std::vector<GateAttempt> out;
	deps_.store.transact([&](LedgerTx& tx) {
		out.clear();
		for (const auto& body : tx.find(kAttempt, kScope, scope)) out.push_back(attempt_of(body));
	});
	return out;
}

std::vector<GateVerdict> Gates::verdicts(const std::string& id) {
	std::vector<GateVerdict> out;
	deps_.store.transact([&](LedgerTx& tx) {
		out.clear();
		for (const auto& body : tx.find(kVerdict, kOfAttempt, id)) out.push_back({body.at("status"), body.at("reportDigest"), body.at("at")});
	});
	return out;
}

std::optional<std::string> Gates::held(const std::string& project, const Json& event) {
	const auto* rule = rule_of(project, event);
	if (rule == nullptr) return "この通知に当たる必須の検査が無い";
	const auto entry = destination(*rule);
	if (!entry) return "検査に使うワークフローが止まっているか、設定した中身と違う";
	std::optional<required::Ticket> ticket;
	try {
		ticket = required::inspect(rule->policy, event, assignment(project, *entry), sha);
	} catch (const std::exception&) {	//読めない通知を合格にしない
		return "通知の形が違う";
	}
	std::optional<GateAttempt> now;
	std::optional<Run> run;
	deps_.store.transact([&](LedgerTx& tx) {
		now = current(tx, ticket->scope);
		run = now && !now->run.empty() ? ledger::run(tx, now->run) : std::nullopt;
	});
	if (!now) return "まだ検査していない";
	if (now->pin != ticket->pin) return "検査したのは別の候補か、別の決まり";
	if (now->status != "passed") return "必須の検査が合格していない: " + now->status;
	const bool receipt = run && (run->status == RunStatus::completed ||
		(run->status == RunStatus::waiting_person && run->state == rule->policy.at("destination").at("receiptStep").get<std::string>()));
	if (!receipt) return "証跡の確認まで進んでいない";
	return std::nullopt;
}

} // namespace concordia::ana::workflows
