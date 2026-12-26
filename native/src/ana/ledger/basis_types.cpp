// Domain: ana-engine
#include "ana/ledger/publication.hpp"
#include "ana/ledger/task_basis.hpp"

#include <algorithm>
#include <array>

namespace concordia::ana {

namespace {

constexpr std::array<std::pair<Verdict, std::string_view>, 8> kVerdicts{{{Verdict::passed, "passed"}, {Verdict::failed, "failed"}, {Verdict::pending, "pending"},
	{Verdict::not_applicable, "not-applicable"}, {Verdict::approved, "approved"}, {Verdict::denied, "denied"}, {Verdict::open, "open"}, {Verdict::resolved, "resolved"}}};
constexpr std::array<std::pair<PushState, std::string_view>, 4> kPush{{{PushState::pending, "pending"}, {PushState::published, "published"},
	{PushState::failed, "failed"}, {PushState::unknown, "unknown"}}};
constexpr std::array<std::pair<Relation, std::string_view>, 4> kRelations{{{Relation::exact, "exact"}, {Relation::contains, "contains"},
	{Relation::absent, "absent"}, {Relation::unknown, "unknown"}}};

template <class T>
std::string_view name_in(const T& table, auto value) {
	const auto found = std::ranges::find(table, value, [](const auto& row) { return row.first; });
	return found == table.end() ? std::string_view("?") : found->second;
}
template <class T>
auto parse_in(const T& table, std::string_view text) -> std::optional<typename T::value_type::first_type> {
	const auto found = std::ranges::find(table, text, [](const auto& row) { return row.second; });
	if (found == table.end()) return std::nullopt;
	return found->first;
}

template <class T>
void put(Json& out, const char* key, const std::optional<T>& value) {
	if (value) out[key] = *value;
}

std::string ref_text(ObjectReader& r, std::string_view key) { return r.text(key); }

std::optional<std::string> optional_commit(ObjectReader& r, std::string_view key) {
	return r.has(key) ? std::optional(r.commit(key)) : std::nullopt;
}

template <class T>
Checked<T> done(ObjectReader& r, T value) {
	if (!r.ok()) return std::unexpected(*r.error());
	return value;
}

Checked<PublicationTarget> read_target(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"targetId", "repoId", "repo", "remoteId", "remoteRef"});
	PublicationTarget out{r.id("targetId"), r.id("repoId"), ref_text(r, "repo"), r.id("remoteId"), ref_text(r, "remoteRef")};
	if (r.ok() && !out.remote_ref.starts_with("refs/heads/")) r.fail("remoteRef", "完全な ref (refs/heads/…) が要る");
	return done(r, std::move(out));
}
Checked<TransferReceipt> read_transfer(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"receiptId", "workId", "changeId", "artifactHash", "routeId", "receiverId", "repoId", "localRef", "cloudHeadSha", "localHeadSha", "clean", "receivedAt"});
	TransferReceipt out;
	out.receipt_id = r.id("receiptId");
	out.work_id = r.id("workId");
	out.change_id = r.id("changeId");
	out.artifact_hash = r.hash("artifactHash");
	out.route_id = r.id("routeId");
	out.receiver_id = r.id("receiverId");
	out.repo_id = r.id("repoId");
	out.local_ref = ref_text(r, "localRef");
	out.cloud_head_sha = r.commit("cloudHeadSha");
	out.local_head_sha = r.commit("localHeadSha");
	out.clean = r.boolean("clean");
	out.received_at = parse_time(r.time("receivedAt")).value_or(0);
	return done(r, std::move(out));
}
Checked<ReviewEvidence> read_review(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"prId", "reviewRevision", "submittedHeadSha", "reviewedHeadSha", "headLineageProof", "planRef", "items", "itemsComplete"});
	ReviewEvidence out;
	out.pr_id = r.id("prId");
	out.review_revision = r.id("reviewRevision");
	out.submitted_head_sha = r.commit("submittedHeadSha");
	out.reviewed_head_sha = r.commit("reviewedHeadSha");
	out.head_lineage_proof = r.optional_id("headLineageProof");
	out.plan_ref = r.id("planRef");
	out.items_complete = r.boolean("itemsComplete");
	if (const Json* items = r.array("items", 0, 1024)) {
		std::size_t index = 0;
		for (const auto& item : *items) {
			ObjectReader i(item, index_path(r.at("items"), index++), {"category", "name", "required", "verdict", "revision", "proof"});
			ReviewItem read;
			read.category = i.one_of("category", {"check", "review", "approval", "blocker"});
			read.name = i.id("name");
			read.required = i.boolean("required");
			const auto verdict = parse_verdict(i.name("verdict"));
			if (!verdict) i.fail("verdict", "知らない判定");
			read.verdict = verdict.value_or(Verdict::pending);
			read.revision = i.id("revision");
			read.proof = i.id("proof");
			if (!i.ok()) {
				r.adopt(*i.error());
				break;
			}
			out.items.push_back(std::move(read));
		}
	}
	return done(r, std::move(out));
}
Checked<PublicationEvidence> read_publication(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"prId", "pushState", "mergeCommitSha", "pushedSha", "integrationBaseSha", "mergeParentSha", "publicationId", "pushedAt", "reason"});
	PublicationEvidence out;
	out.pr_id = r.id("prId");
	out.push_state = parse_push_state(r.one_of("pushState", {"pending", "published", "failed", "unknown"})).value_or(PushState::unknown);
	out.merge_commit_sha = optional_commit(r, "mergeCommitSha");
	out.pushed_sha = optional_commit(r, "pushedSha");
	out.integration_base_sha = optional_commit(r, "integrationBaseSha");
	out.merge_parent_sha = optional_commit(r, "mergeParentSha");
	out.publication_id = r.optional_id("publicationId");
	if (const auto at = r.optional_time("pushedAt")) out.pushed_at = parse_time(*at);
	out.reason = r.optional_text("reason").value_or("");
	return done(r, std::move(out));
}
Checked<RemoteObservation> read_remote(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"repoId", "remoteId", "ref", "tipSha", "lookedForSha", "forPublicationId", "relation", "verifiedAt", "proof"});
	RemoteObservation out;
	out.repo_id = r.id("repoId");
	out.remote_id = r.id("remoteId");
	out.ref = ref_text(r, "ref");
	out.tip_sha = optional_commit(r, "tipSha");
	out.looked_for_sha = r.commit("lookedForSha");
	out.for_publication_id = r.id("forPublicationId");
	out.relation = parse_relation(r.one_of("relation", {"exact", "contains", "absent", "unknown"})).value_or(Relation::unknown);
	out.verified_at = parse_time(r.time("verifiedAt")).value_or(0);
	out.proof = r.id("proof");
	return done(r, std::move(out));
}

} // namespace

std::string_view name_of(Verdict value) { return name_in(kVerdicts, value); }
std::string_view name_of(PushState value) { return name_in(kPush, value); }
std::string_view name_of(Relation value) { return name_in(kRelations, value); }
std::optional<Verdict> parse_verdict(std::string_view text) { return parse_in(kVerdicts, text); }
std::optional<PushState> parse_push_state(std::string_view text) { return parse_in(kPush, text); }
std::optional<Relation> parse_relation(std::string_view text) { return parse_in(kRelations, text); }

Json to_json(const TaskBasis& v) {
	Json criteria = Json::array();
	for (const auto& c : v.criteria) criteria.push_back(Json{{"id", c.id}, {"definitionRef", c.definition_ref}});
	Json out = Json::object();
	out["tenant"] = v.tenant;
	out["project"] = v.project;
	out["taskId"] = v.task_id;
	out["revision"] = v.revision;
	out["goal"] = v.goal;
	out["preconditions"] = v.preconditions;
	out["criteria"] = std::move(criteria);
	out["needsHumanMapping"] = v.needs_human_mapping;
	return out;
}

Checked<TaskBasis> parse_task_basis(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"tenant", "project", "taskId", "revision", "goal", "preconditions", "criteria", "needsHumanMapping"});
	TaskBasis out;
	out.tenant = r.id("tenant");
	out.project = r.id("project");
	out.task_id = r.id("taskId");
	out.revision = r.id("revision");
	out.goal = r.text("goal");
	if (const Json* list = r.array("preconditions", 0, 64)) {
		for (const auto& item : *list) {
			if (item.is_string() && is_text(item.get_ref<const std::string&>())) out.preconditions.push_back(item.get<std::string>());
			else r.fail("preconditions", "Text だけ");
		}
	}
	if (const Json* list = r.array("criteria", 0, 64)) {
		std::size_t index = 0;
		for (const auto& item : *list) {
			ObjectReader c(item, index_path(r.at("criteria"), index++), {"id", "definitionRef"});
			Criterion criterion{c.id("id"), c.id("definitionRef")};
			if (!c.ok()) r.adopt(*c.error());
			if (std::ranges::any_of(out.criteria, [&criterion](const Criterion& known) { return known.id == criterion.id; })) r.fail("criteria", "id が重複: " + criterion.id);
			out.criteria.push_back(std::move(criterion));
		}
	}
	out.needs_human_mapping = r.boolean("needsHumanMapping");
	return done(r, std::move(out));
}

Json to_json(const PublicationBundle& v) {
	Json out = Json::object();
	out["workId"] = v.work_id;
	out["target"] = Json{{"targetId", v.target.target_id}, {"repoId", v.target.repo_id}, {"repo", v.target.repo}, {"remoteId", v.target.remote_id}, {"remoteRef", v.target.remote_ref}};
	if (v.transfer) {
		const auto& t = *v.transfer;
		out["transfer"] = Json{{"receiptId", t.receipt_id}, {"workId", t.work_id}, {"changeId", t.change_id}, {"artifactHash", t.artifact_hash},
			{"routeId", t.route_id}, {"receiverId", t.receiver_id}, {"repoId", t.repo_id}, {"localRef", t.local_ref}, {"cloudHeadSha", t.cloud_head_sha},
			{"localHeadSha", t.local_head_sha}, {"clean", t.clean}, {"receivedAt", format_time(t.received_at)}};
	}
	if (v.review) {
		const auto& e = *v.review;
		Json items = Json::array();
		for (const auto& i : e.items) {
			items.push_back(Json{{"category", i.category}, {"name", i.name}, {"required", i.required}, {"verdict", std::string(name_of(i.verdict))},
				{"revision", i.revision}, {"proof", i.proof}});
		}
		Json review{{"prId", e.pr_id}, {"reviewRevision", e.review_revision}, {"submittedHeadSha", e.submitted_head_sha}, {"reviewedHeadSha", e.reviewed_head_sha},
			{"planRef", e.plan_ref}, {"items", std::move(items)}, {"itemsComplete", e.items_complete}};
		put(review, "headLineageProof", e.head_lineage_proof);
		out["review"] = std::move(review);
	}
	if (v.publication) {
		const auto& p = *v.publication;
		Json publication{{"prId", p.pr_id}, {"pushState", std::string(name_of(p.push_state))}};
		put(publication, "mergeCommitSha", p.merge_commit_sha);
		put(publication, "pushedSha", p.pushed_sha);
		put(publication, "integrationBaseSha", p.integration_base_sha);
		put(publication, "mergeParentSha", p.merge_parent_sha);
		put(publication, "publicationId", p.publication_id);
		if (p.pushed_at) publication["pushedAt"] = format_time(*p.pushed_at);
		if (!p.reason.empty()) publication["reason"] = p.reason;
		out["publication"] = std::move(publication);
	}
	if (v.remote) {
		const auto& o = *v.remote;
		Json remote{{"repoId", o.repo_id}, {"remoteId", o.remote_id}, {"ref", o.ref}, {"lookedForSha", o.looked_for_sha}, {"forPublicationId", o.for_publication_id},
			{"relation", std::string(name_of(o.relation))}, {"verifiedAt", format_time(o.verified_at)}, {"proof", o.proof}};
		put(remote, "tipSha", o.tip_sha);
		out["remote"] = std::move(remote);
	}
	return out;
}

Checked<PublicationBundle> parse_publication_bundle(const Json& value) {
	ObjectReader r(value, "publication", {"workId", "target", "transfer", "review", "publication", "remote"});
	PublicationBundle out;
	out.work_id = r.id("workId");
	const auto read = [&r](std::string_view key, auto parse, auto& target) {
		const Json* member = r.optional_member(key);
		if (member == nullptr) return;
		auto parsed = parse(*member, r.at(key));
		if (parsed) target = std::move(*parsed);
		else r.adopt(parsed.error());
	};
	if (!r.has("target")) r.fail("target", "必須");
	read("target", read_target, out.target);
	read("transfer", read_transfer, out.transfer);
	read("review", read_review, out.review);
	read("publication", read_publication, out.publication);
	read("remote", read_remote, out.remote);
	return done(r, std::move(out));
}

} // namespace concordia::ana
