// Domain: ana-engine
#include "ana/connect/actio_basis.hpp"

#include "actio/failure.hpp"
#include "ana/connect/task_conditions.hpp"
#include "ana/contract/cbor.hpp"
#include "shared/text.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <limits>

namespace concordia::ana {

namespace {

constexpr std::size_t kMaxItems = 64;	//TaskBasis の配列の上限
constexpr std::size_t kGoalLetters = 128;	//4 byte の字だけでも Text の 512 byte に収まる

std::unexpected<BasisFailure> failed(BasisFailureKind kind, std::string message) {
	return std::unexpected(BasisFailure{kind, std::move(message)});
}

BasisFailure failure_of(const std::string& thrown) {
	const auto known = actio::describe_failure(thrown);
	auto kind = BasisFailureKind::unavailable;
	if (thrown == actio::rejected_message(404)) return {BasisFailureKind::not_found, "Actio にタスクが見つかりません。"};
	if (known.code == "actio_scope_denied") kind = BasisFailureKind::out_of_scope;
	if (known.code == "actio_project_ambiguous") kind = BasisFailureKind::ambiguous;
	if (known.code == "actio_response_invalid") kind = BasisFailureKind::invalid_response;
	return {kind, known.message};
}

//詳細の応答には鍵が必ずある (値は null でよい)。鍵が無いのは要約で、条件が無いことの証拠にならない
std::optional<std::string> detail_text(const Json& task, const char* key) {
	const auto found = task.find(key);
	if (found == task.end() || (!found->is_null() && !found->is_string())) return std::nullopt;
	return found->is_null() ? std::string() : normalize_task_text(found->get<std::string>());
}

std::string one_line(const std::string& text) { return shared::clip_text(text, std::numeric_limits<std::size_t>::max()); }

} // namespace

std::string_view name_of(BasisFailureKind value) {
	switch (value) {
	case BasisFailureKind::invalid_reference: return "invalid-reference";
	case BasisFailureKind::not_registered: return "not-registered";
	case BasisFailureKind::ambiguous: return "ambiguous";
	case BasisFailureKind::out_of_scope: return "out-of-scope";
	case BasisFailureKind::not_found: return "not-found";
	case BasisFailureKind::invalid_response: return "invalid-response";
	case BasisFailureKind::unavailable: return "unavailable";
	}
	return "unavailable";
}

std::expected<ActioBasis, BasisFailure> basis_from_task(const TaskRef& ref, const Json& task) {
	const auto title = detail_text(task, "title");
	const auto description = detail_text(task, "description");
	const auto requirements = detail_text(task, "requirements");
	if (!title || !description || !requirements) return failed(BasisFailureKind::invalid_response, "Actio の応答にタスクの説明か要件がありません (要約の応答)。");
	std::vector<std::string> blocked_by;
	if (const auto found = task.find("blockedBy"); found != task.end()) blocked_by = found->get<std::vector<std::string>>();
	std::ranges::sort(blocked_by);

	ActioBasis out;
	auto& basis = out.basis;
	basis.tenant = ref.tenant;
	basis.project = ref.project;
	basis.task_id = ref.task_id;
	basis.goal = shared::clip_text(*title, kGoalLetters);
	if (!is_text(basis.goal)) return failed(BasisFailureKind::invalid_response, "Actio のタスクの題をゴールとして読めません。");
	auto revision = cbor::digest(Json{{"title", *title}, {"description", *description}, {"requirements", *requirements}, {"blockedBy", blocked_by}});
	if (!revision) return failed(BasisFailureKind::invalid_response, "Actio のタスクの版を計算できません: " + revision.error().text());
	basis.revision = std::move(*revision);

	const auto stated = read_task_conditions(*requirements, ConditionScope::whole);
	const auto described = read_task_conditions(*description, ConditionScope::headed);
	auto criteria = stated.criteria;
	criteria.insert(criteria.end(), described.criteria.begin(), described.criteria.end());
	for (const auto& id : blocked_by) basis.preconditions.push_back("Actio のタスク " + id + " が完了している");
	for (const auto* list : {&stated.preconditions, &described.preconditions}) {
		for (const auto& text : *list) basis.preconditions.push_back(one_line(text));
	}
	const bool preconditions_fit = basis.preconditions.size() <= kMaxItems
		&& std::ranges::all_of(basis.preconditions, [](const auto& text) { return is_text(text); });
	basis.needs_human_mapping = stated.ambiguous || described.ambiguous || criteria.empty() || criteria.size() > kMaxItems || !preconditions_fit;
	if (basis.needs_human_mapping) {
		if (!preconditions_fit) basis.preconditions.clear();
		out.unmapped_text = *description + (description->empty() || requirements->empty() ? "" : "\n\n") + *requirements;
		return out;
	}
	for (const auto& text : criteria) {
		Criterion criterion{"criterion-" + std::to_string(basis.criteria.size() + 1), "sha256." + lapilli::crypto::sha256_hex(text)};
		out.definitions.emplace(criterion.definition_ref, text);
		basis.criteria.push_back(std::move(criterion));
	}
	return out;
}

ActioBasisReader::ActioBasisReader(actio::ActioRequest request, Bindings bindings) : request_(std::move(request)), bindings_(std::move(bindings)) {}

std::expected<ActioBasis, BasisFailure> ActioBasisReader::read(const TaskRef& ref) const {
	if (!is_id(ref.tenant) || !is_id(ref.project) || !is_id(ref.task_id)) return failed(BasisFailureKind::invalid_reference, "タスクの指定が ID の形でありません。");
	try {
		const auto bindings = bindings_(actio::BindingScope::project(ref.project));
		if (bindings.empty()) return failed(BasisFailureKind::not_registered, "プロジェクト " + ref.project + " と Actio の対応がありません。");
		if (bindings.size() > 1) return failed(BasisFailureKind::ambiguous, "プロジェクト " + ref.project + " と Actio の対応が複数あります。");
		//範囲の検査は get に任せる。get の戻り値は知らない鍵 (requirements) を落とすので、応答の方を残して読む
		Json response;
		actio::WorkflowClient client([this, &response](const actio::Binding& binding, const std::string& method, const std::string& path,
												const std::optional<Json>& body) {
			if (method != "GET") throw actio::ActioError("Actio task basis is read-only");
			response = request_(binding, method, path, body);
			return response;
		});
		const auto checked = client.get(bindings.front(), ref.task_id);
		if (checked.at("id") != ref.task_id) return failed(BasisFailureKind::invalid_response, "Actio が別のタスクを返しました。");
		return basis_from_task(ref, response.at("task"));
	} catch (const std::exception& e) {
		return std::unexpected(failure_of(e.what()));
	}
}

} // namespace concordia::ana
