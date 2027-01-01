// Domain: custom-frontend
// @implements SPEC-CC-CUSTOM-FRONTEND-READER
#include "custom_frontend/reader.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>

namespace concordia::custom_frontend {

using lapilli::http::ServerRequest;

namespace {

constexpr std::size_t kMaxEntries = 400;
constexpr std::size_t kMarkLength = 32;
constexpr const char* kFrom = "custom-frontend";	//番地ではないので、同じ機械と tailnet の信用は効かない

} // namespace

Answer Reader::ask(const App& app, const std::string& user, const FrontOperation& operation, const Json& input) const {
	const auto call = interfaces::call_of(*operation.listed, input);
	ServerRequest request;
	request.method = call.method;
	request.target = call.path;
	const auto mark = call.path.find('?');
	request.path = call.path.substr(0, mark);
	if (mark != std::string::npos) request.query = call.path.substr(mark + 1);
	if (call.body) {
		request.body = lapilli::json::stringify(*call.body);
		request.headers.emplace_back("content-type", "application/json");
	}
	request.remote_address = kFrom;
	//一覧に照らし直す。組み立てた要求が別の操作に当たるなら通さない
	if (interfaces::match_operation(request) != operation.listed) return refused(400, "invalid_input");
	http::RequestContext context;
	context.viewer.user_id = user;
	context.public_side = true;
	context.client = app.id;
	context.client_name = app.name;
	context.admin_actor = operation.writes ? web_sso::AdminActor::Allowed : web_sso::AdminActor::Missing;	//鍵で来た要求 (http/interface_routes の pass_client) と同じ
	const auto response = dispatch_(request, context);
	if (response.body.size() > kMaxAnswer) return refused(413, "answer_too_large", "1 回で返せる大きさを超えた。絞って頼む");
	const auto body = lapilli::json::try_parse(response.body);
	return {response.status, body ? *body : Json{{"error", "not_json"}}};
}

Answer Reader::fetch(const App& app, const std::string& user, const FrontOperation& operation, const Json& input) const {
	try {
		if (operation.listed != nullptr) return ask(app, user, operation, input);
		if (!workflows_.read) return refused(503, "workflows_not_open", "この Cc では、ワークフローの登録を開いていない");
		switch (*operation.workflow) {
		case WorkflowVerb::list: return workflows_.read(user, "", "");
		case WorkflowVerb::parts: return workflows_.read(user, "parts", input.at("project").get<std::string>());
		case WorkflowVerb::show: {
			const auto uid = input.at("uid").get<std::string>();
			//部品や検査の道に化けない、ワークフローの ID だけ
			if (uid.empty() || uid == "parts" || uid == "gates" || uid.find('/') != std::string::npos) return refused(404, "workflow_not_found");
			return workflows_.read(user, uid, "");
		}
		case WorkflowVerb::check: return workflows_.check(user, input.at("draft"));
		case WorkflowVerb::draft:
		case WorkflowVerb::drafts: break;	//service が答える
		}
		return refused(404, "operation_not_listed");
	} catch (const std::exception&) {
		return refused(500, "read_failed");
	}
}

Seen Reader::read(const App& app, const std::string& user, const FrontOperation& operation, const Json& input) {
	const auto key = user + "\n" + operation.name + "\n" + lapilli::json::stringify(input);
	std::shared_ptr<Entry> entry;
	{
		const std::lock_guard lock(mutex_);
		auto& slot = entries_[key];
		if (!slot) slot = std::make_shared<Entry>();
		entry = slot;
		entry->touched_at = now_ms_();
		if (entries_.size() > kMaxEntries) entries_.erase(std::ranges::min_element(entries_, {}, [](const auto& item) { return item.second->touched_at; }));
	}
	const std::lock_guard lock(entry->mutex);
	const auto now = now_ms_();
	if (entry->filled && now - entry->seen.at < operation.fresh_ms) return entry->seen;
	auto answer = fetch(app, user, operation, input);
	const auto mark = lapilli::crypto::sha256_hex(std::to_string(answer.status) + lapilli::json::stringify(answer.body)).substr(0, kMarkLength);
	entry->seen = {.answer = std::move(answer), .mark = mark, .at = now};
	entry->filled = true;
	return entry->seen;
}

Answer Reader::write(const App& app, const std::string& user, const FrontOperation& operation, const Json& input) { return fetch(app, user, operation, input); }

void Reader::forget(const std::string& user) {
	const auto head = user + "\n";
	const std::lock_guard lock(mutex_);
	std::erase_if(entries_, [&](const auto& item) { return item.first.starts_with(head); });
}

} // namespace concordia::custom_frontend
