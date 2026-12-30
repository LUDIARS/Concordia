// Domain: ana-engine
// Actio のタスク → TaskBasis (範囲・版・項目の分け方)。偽の Actio 要求で、送った method も見る
#include "ana/connect/actio_basis.hpp"
#include "ana/connect/task_conditions.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using namespace concordia::ana;

namespace {

Json task(const std::string& requirements) {
	return Json{{"id", "t-1"}, {"title", "読み取り口を作る"}, {"description", "Actio の条件を読む"}, {"requirements", requirements}, {"projectId", "Cc"},
		{"ownerId", "actio-local"}, {"teamId", nullptr}, {"status", "open"}, {"source", actio::kWorkflowSource}, {"sourceRef", "s"},
		{"pluginId", actio::kWorkflowSource}, {"pluginPayload", Json::object()}, {"createdAt", "2026-12-23T00:00:00.000Z"},
		{"updatedAt", "2026-12-23T00:00:00.000Z"}, {"completionEvidence", nullptr}, {"blockedBy", Json::array()}};
}

struct Setup {
	Json stored = task("- 正常系が通る\n- 範囲外を拒む");
	std::vector<actio::Binding> bindings{binding()};
	std::optional<std::string> thrown;
	std::vector<std::string> methods;

	static actio::Binding binding() {
		auto out = actio::local_access();
		out.owner_id = "actio-local";
		out.project = "concordia";
		out.project_id = "Cc";
		return out;
	}
	auto read(const TaskRef& ref = {"t", "concordia", "t-1"}) {
		const ActioBasisReader reader(
			[this](const actio::Binding&, const std::string& method, const std::string&, const std::optional<Json>&) {
				methods.push_back(method);
				if (thrown) throw actio::ActioError(*thrown);
				return Json{{"task", stored}};
			},
			[this](const std::optional<actio::BindingScope>&) { return bindings; });
		return reader.read(ref);
	}
	BasisFailureKind failure(const TaskRef& ref = {"t", "concordia", "t-1"}) {
		const auto out = read(ref);
		LAPILLI_CHECK(!out.has_value());
		LAPILLI_CHECK(!out.error().message.empty());
		return out.error().kind;
	}
};

TaskConditions whole(std::string_view text) { return read_task_conditions(normalize_task_text(text), ConditionScope::whole); }

} // namespace

LAPILLI_TEST("a listed task becomes a pinned basis") {
	Setup s;
	s.stored["blockedBy"] = Json::array({"t-0"});
	const auto out = s.read();
	LAPILLI_CHECK(out.has_value());
	const auto& basis = out->basis;
	LAPILLI_CHECK_EQ(basis.goal, std::string("読み取り口を作る"));
	LAPILLI_CHECK(!basis.needs_human_mapping);
	LAPILLI_CHECK_EQ(basis.criteria.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(basis.criteria[1].id, std::string("criterion-2"));
	LAPILLI_CHECK_EQ(out->definitions.at(basis.criteria[1].definition_ref), std::string("範囲外を拒む"));
	LAPILLI_CHECK_EQ(basis.preconditions.size(), std::size_t{1});
	const auto parsed = parse_task_basis(to_json(basis), "basis");
	LAPILLI_CHECK(parsed.has_value() && *parsed == basis);
}

LAPILLI_TEST("the revision follows the conditions and not the progress") {
	Setup s;
	const auto before = s.read()->basis.revision;
	LAPILLI_CHECK(is_hash(before));
	s.stored["status"] = "in_progress";
	s.stored["updatedAt"] = "2026-12-24T00:00:00.000Z";
	s.stored["pluginPayload"] = Json{{"runs", Json::array({Json{{"run_id", "r"}}})}};
	s.stored["completionEvidence"] = Json{{"commits", Json::array({Json{{"sha", "abc"}}})}};
	s.stored["requirements"] = "- 正常系が通る  \r\n- 範囲外を拒む\n";
	LAPILLI_CHECK_EQ(s.read()->basis.revision, before);
	for (const auto& [key, value] : std::vector<std::pair<std::string, Json>>{
			 {"title", "別のゴール"}, {"description", "別の説明"}, {"requirements", "- 正常系が通る"}, {"blockedBy", Json::array({"t-0"})}}) {
		const auto kept = s.stored;
		s.stored[key] = value;
		LAPILLI_CHECK(s.read()->basis.revision != before);
		s.stored = kept;
	}
}

LAPILLI_TEST("ticking a checkbox does not move the revision") {
	Setup s;
	s.stored["requirements"] = "- [ ] a\n- [ ] b";
	const auto before = s.read();
	s.stored["requirements"] = "- [x] a\n- [X] b";
	const auto after = s.read();
	LAPILLI_CHECK(before->basis == after->basis);
	LAPILLI_CHECK_EQ(after->definitions.at(after->basis.criteria[0].definition_ref), std::string("a"));
}

LAPILLI_TEST("free text is left to a person") {
	Setup s;
	for (const std::string text : {"正しく動くこと", "- a\nただし急ぎでない場合を除く", "", "## 背景\n- a\n- b"}) {
		s.stored["requirements"] = text;
		const auto out = s.read();
		LAPILLI_CHECK(out.has_value());
		LAPILLI_CHECK(out->basis.needs_human_mapping);
		LAPILLI_CHECK(out->basis.criteria.empty());
		LAPILLI_CHECK(out->unmapped_text.find(text) != std::string::npos);
		LAPILLI_CHECK(parse_task_basis(to_json(out->basis), "basis").has_value());
	}
	s.stored["requirements"] = nullptr;
	LAPILLI_CHECK(s.read()->basis.needs_human_mapping);
}

LAPILLI_TEST("the shapes Actio writes are split into items") {
	const auto spec = whole("Pf SPEC-1 / version 2 / approved\n精査: 問題なし\n- 一覧が出る\n- 並べ替えできる\n前提: ログイン済み\n事後条件: 記録が残る");
	LAPILLI_CHECK(!spec.ambiguous);
	LAPILLI_CHECK(spec.criteria == std::vector<std::string>({"一覧が出る", "並べ替えできる", "記録が残る"}));
	LAPILLI_CHECK(spec.preconditions == std::vector<std::string>{"ログイン済み"});
	const auto chat = whole("- a\n- b\n\n確認理由: 妥当");
	LAPILLI_CHECK(!chat.ambiguous && chat.criteria.size() == 2);
	LAPILLI_CHECK(whole("Pf 仕様修正タスク p/t (revision 1)\nシーン: 題 (app)\n精査: 済\n指摘:\n1. ボタンが遠い").ambiguous);
}

LAPILLI_TEST("headings, nesting and mixed lists") {
	const auto headed = whole("## 前提条件\n1. x\n\n## 完了条件 (確認できる形で)\n- a\n  - a の詳細\n- b\n\n## メモ\n自由な文");
	LAPILLI_CHECK(!headed.ambiguous);
	LAPILLI_CHECK(headed.criteria == std::vector<std::string>({"a\n- a の詳細", "b"}));
	LAPILLI_CHECK(headed.preconditions == std::vector<std::string>{"x"});
	//名の無い箇条書きが別にあれば、どちらが条件か決められない
	LAPILLI_CHECK(whole("- やること\n\n## 完了条件\n- a").ambiguous);
	LAPILLI_CHECK(whole("## 完了条件\nすべて動く").ambiguous);
	const auto prose = read_task_conditions("- ただの箇条書き\n\n完了条件:\n- a", ConditionScope::headed);
	LAPILLI_CHECK(!prose.ambiguous && prose.criteria == std::vector<std::string>{"a"});
}

LAPILLI_TEST("a description with named conditions is enough when requirements are empty") {
	Setup s;
	s.stored["requirements"] = nullptr;
	s.stored["description"] = "背景の文\n\n## 完了条件\n- a\n- b";
	const auto out = s.read();
	LAPILLI_CHECK(!out->basis.needs_human_mapping && out->basis.criteria.size() == 2);
}

LAPILLI_TEST("more conditions than a basis can hold go to a person") {
	Setup s;
	std::string many;
	for (int i = 0; i < 65; ++i) many += "- 条件 " + std::to_string(i) + "\n";
	s.stored["requirements"] = many;
	const auto out = s.read();
	LAPILLI_CHECK(out->basis.needs_human_mapping && out->basis.criteria.empty());
}

LAPILLI_TEST("unreadable and out of scope tasks fail with a reason") {
	Setup s;
	LAPILLI_CHECK(s.failure({"t", "concordia", "bad id"}) == BasisFailureKind::invalid_reference);
	s.stored["ownerId"] = "someone";
	LAPILLI_CHECK(s.failure() == BasisFailureKind::out_of_scope);
	s.stored = task("- a");
	s.stored["source"] = "chat-intake";
	LAPILLI_CHECK(s.failure() == BasisFailureKind::out_of_scope);
	s.stored = task("- a");
	s.stored["id"] = "t-2";
	LAPILLI_CHECK(s.failure() == BasisFailureKind::invalid_response);
	s.stored = task("- a");
	s.stored.erase("requirements");
	LAPILLI_CHECK(s.failure() == BasisFailureKind::invalid_response);
	s.thrown = actio::rejected_message(404);
	LAPILLI_CHECK(s.failure() == BasisFailureKind::not_found);
	for (const auto* reason : {actio::kReadTimedOut, actio::kServiceUnavailable, "something else"}) {
		s.thrown = reason;
		LAPILLI_CHECK(s.failure() == BasisFailureKind::unavailable);
	}
	s.bindings.clear();
	LAPILLI_CHECK(s.failure() == BasisFailureKind::not_registered);
	s.bindings = {Setup::binding(), Setup::binding()};
	LAPILLI_CHECK(s.failure() == BasisFailureKind::ambiguous);
}

LAPILLI_TEST("reading never writes, even where the client would bind a team") {
	Setup s;
	s.bindings[0].team_id = "team-1";
	LAPILLI_CHECK(s.read().has_value());
	LAPILLI_CHECK(s.methods == std::vector<std::string>{"GET"});
}
