// Domain: service-chain
#include "chain/delegation_service.hpp"

#include "chain/json_bridge.hpp"
#include "proposals/domain.hpp"

#include <lapilli/text.hpp>
#include <portus/cbor.hpp>

#include <algorithm>
#include <initializer_list>
#include <set>
#include <stdexcept>
#include <utility>

namespace concordia::chain {

using lapilli::Json;

namespace {

constexpr celeritas::ContractErrors kErrors{.version_unsupported = std::to_underlying(DelegationError::version_unsupported),
	.unauthenticated = std::to_underlying(DelegationError::unauthenticated),
	.busy = std::to_underlying(DelegationError::busy),
	.unavailable = std::to_underlying(DelegationError::unavailable)};

celeritas::Refusal refusal(DelegationError error, std::string message) {
	const bool retryable = error == DelegationError::busy || error == DelegationError::unavailable;
	return {.code = std::to_underlying(error), .retryable = retryable, .message = std::move(message), .diagnostics = {}};
}
celeritas::Refusal not_open() { return refusal(DelegationError::unavailable, "delegations are not available now"); }

celeritas::Refusal refusal_of(delegation::Problem problem) {
	switch (problem) {
	case delegation::Problem::invalid: return refusal(DelegationError::invalid_argument, "project, title, body or reference is blank or too long");
	case delegation::Problem::project_unregistered: return refusal(DelegationError::project_unregistered, "project is not registered in Concordia");
	case delegation::Problem::conflict: return refusal(DelegationError::conflict, "requestKey was used for a different request");
	case delegation::Problem::not_found: return refusal(DelegationError::not_found, "no such delegation");
	case delegation::Problem::busy: return refusal(DelegationError::busy, "too many delegations wait for the owner's approval");
	}
	return not_open();
}

//要求の形が違う。文には項目の名前だけを書く
class BadParams : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

void only(const Json& params, std::initializer_list<std::string_view> known) {
	for (const auto& [name, value] : params.items()) {
		if (std::ranges::find(known, name) == known.end()) throw BadParams("unknown field: " + lapilli::text::js_slice(name, 0, 64));
	}
}
std::optional<std::string> optional_text(const Json& params, const char* name, std::size_t max, bool lines = false) {
	const auto it = params.find(name);
	if (it == params.end()) return std::nullopt;
	if (!it->is_string()) throw BadParams(std::string(name) + " must be a string");
	auto text = it->get<std::string>();
	const auto length = lapilli::text::js_length(text);
	if (length < 1 || length > max) throw BadParams(std::string(name) + " must have 1 to " + std::to_string(max) + " characters");
	if (lines ? text.find('\0') != std::string::npos : proposals::has_control_char(text)) throw BadParams(std::string(name) + " has a control character");
	return text;
}
std::string text(const Json& params, const char* name, std::size_t max, bool lines = false) {
	auto value = optional_text(params, name, max, lines);
	if (!value) throw BadParams(std::string(name) + " is required");
	return std::move(*value);
}
constexpr std::size_t kReadMaxIdBytes = 200;
std::string id_in(const Json& params) { return text(params, "id", 96); }

Json nullable(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

} // namespace

Json delegation_json(const delegation::Delegation& item) {
	const auto& now = item.progress;
	Json result = nullptr;
	if (now.result) result = Json{{"summary", now.result->summary}, {"resultUrl", nullable(now.result->result_url)}};
	return Json{{"id", item.id}, {"requestKey", item.request_key}, {"project", item.project}, {"title", item.title}, {"reference", nullable(item.reference)},
		{"state", std::string(delegation::name_of(now.state))}, {"final", now.final}, {"reason", nullable(now.reason)}, {"result", std::move(result)},
		{"createdAt", item.created_at}, {"updatedAt", item.updated_at}};
}

DelegationService::DelegationService(DelegationServiceOptions options)
	: options_(std::move(options)), chains_([this] {
		  celeritas::ChainServiceOptions chain;
		  chain.stop = [this](const portus::ChainKey& key, std::span<const std::string>) { stop_watch(key); };
		  chain.log = options_.log;
		  return chain;
	  }()) {}
DelegationService::~DelegationService() { stop(); }
void DelegationService::stop() { chains_.stop(); }

std::vector<celeritas::Operation> DelegationService::operations() {
	auto out = chains_.operations({watch_entrance()});
	out.push_back(single(kDelegationSubmit, kDelegationWriteScope, &DelegationService::submit));
	out.push_back(single(kDelegationRead, kDelegationReadScope, &DelegationService::read));
	out.push_back(single(kDelegationWithdraw, kDelegationWriteScope, &DelegationService::withdraw));
	return out;
}

// ---- 一度だけ答える操作 ----

celeritas::Operation DelegationService::single(std::uint16_t number, const char* scope, Handler run) {
	celeritas::Operation out;
	out.number = number;
	out.contract_versions = {kDelegationVersion};
	out.errors = kErrors;
	out.handle = [this, scope, run](celeritas::Request&& request, celeritas::Reply reply) {
		const auto& service = request.caller.service;
		if (!options_.has_scope(service, scope)) {
			reply.refuse(refusal(DelegationError::forbidden, std::string("the service is not registered with ") + scope));
			return;
		}
		if (desk_.load() == nullptr) {
			reply.refuse(not_open());
			return;
		}
		try {
			auto answered = (this->*run)(service, from_portus(request.params));
			if (!answered) {
				reply.refuse(std::move(answered.error()));
				return;
			}
			auto body = portus::cbor_encode(to_portus(*answered)).bytes;
			if (!body) throw std::runtime_error("the answer cannot be encoded");
			reply.finish(std::move(*body));
		} catch (const BadParams& error) {
			reply.refuse(refusal(DelegationError::invalid_argument, error.what()));
		} catch (const std::exception& error) {
			//DB の失敗など。submit は同じ鍵で送り直せるので、やり直してよい
			if (options_.log) options_.log(std::string("delegation service: ") + error.what());
			reply.refuse(not_open());
		}
	};
	return out;
}

DelegationService::Answered DelegationService::submit(const std::string& service, const Json& params) {
	only(params, {"requestKey", "project", "title", "body", "reference", "dataClass"});
	delegation::Submission input;
	input.service = service;
	input.request_key = text(params, "requestKey", 200);
	input.project = text(params, "project", 100);
	input.title = text(params, "title", 400);
	input.body = text(params, "body", 7000, true);
	input.reference = optional_text(params, "reference", 256);
	if (const auto name = optional_text(params, "dataClass", 32)) {
		const auto data_class = federation::parse_data_class(*name);
		if (!data_class) throw BadParams("dataClass is unknown");
		input.data_class = *data_class;
	}
	const auto submitted = desk_.load()->submit(input);
	if (!submitted) return std::unexpected(refusal_of(submitted.error()));
	return Json{{"delegation", delegation_json(submitted->delegation)}, {"created", submitted->created}};
}

DelegationService::Answered DelegationService::read(const std::string& service, const Json& params) {
	only(params, {"ids"});
	const auto ids = params.find("ids");
	if (ids == params.end() || !ids->is_array() || ids->empty() || ids->size() > kReadMaxIds) throw BadParams("ids must have 1 to " + std::to_string(kReadMaxIds) + " items");
	std::set<std::string> seen;
	Json found = Json::array();
	Json missing = Json::array();
	for (const auto& id : *ids) {
		//HTTP の口で作った前の委託の番号も混ざる。形の違う番号で、ほかの番号まで読めなくしない
		if (!id.is_string() || id.get_ref<const std::string&>().size() > kReadMaxIdBytes) throw BadParams("ids must be strings up to " + std::to_string(kReadMaxIdBytes) + " bytes");
		const auto name = id.get<std::string>();
		if (!seen.insert(name).second) throw BadParams("ids has the same item twice");
		if (const auto item = desk_.load()->find(service, name)) found.push_back(delegation_json(*item));
		else missing.push_back(name);
	}
	return Json{{"delegations", std::move(found)}, {"missing", std::move(missing)}};
}

DelegationService::Answered DelegationService::withdraw(const std::string& service, const Json& params) {
	only(params, {"id", "reason"});
	const auto done = desk_.load()->withdraw(service, id_in(params), optional_text(params, "reason", 400).value_or(""));
	if (!done) return std::unexpected(refusal_of(done.error()));
	return Json{{"delegation", delegation_json(done->delegation)}, {"withdrawn", done->withdrawn}};
}

// ---- 見守り ----

celeritas::ChainEntrance DelegationService::watch_entrance() {
	celeritas::ChainEntrance out;
	auto& declared = out.declaration;
	declared.operation = kDelegationWatch;
	declared.contract_version = kDelegationVersion;
	declared.root_name = "delegation-watch";
	declared.timeout_ms = options_.watch_timeout_ms;
	declared.cancellable = true;
	declared.read_only = true;
	out.errors = kErrors;
	out.check = [this](const celeritas::Request& request) { return check_watch(request); };
	out.begin = [this](const portus::ChainKey& key, const celeritas::Request& request) { begin_watch(key, request); };
	return out;
}

std::optional<celeritas::Refusal> DelegationService::check_watch(const celeritas::Request& request) {
	const auto& service = request.caller.service;
	if (!options_.has_scope(service, kDelegationReadScope)) return refusal(DelegationError::forbidden, std::string("the service is not registered with ") + kDelegationReadScope);
	auto* desk = desk_.load();
	if (desk == nullptr) return not_open();
	try {
		const auto params = from_portus(request.params);
		only(params, {"ctx", "id"});
		if (!desk->find(service, id_in(params))) return refusal_of(delegation::Problem::not_found);
	} catch (const BadParams& error) {
		return refusal(DelegationError::invalid_argument, error.what());
	}
	return std::nullopt;
}

void DelegationService::begin_watch(const portus::ChainKey& key, const celeritas::Request& request) {
	const auto id = id_in(from_portus(request.params));
	//読んでから控えるまでに変わった分を、取りこぼさない
	const std::lock_guard lock(mutex_);
	const auto item = desk_.load()->find(key.service, id);
	if (!item) throw std::runtime_error("the delegation is gone");
	auto& watches = watches_[id];
	//期限や取消で終わった見守りを片付ける。委託が動かない間、見守り直すたびに増えていくため
	std::erase_if(watches, [&](const Watch& old) {
		bool finished = true;
		chains_.advance(old.key, [&](portus::ChainTree& tree, std::int64_t) { finished = tree.finished(); });
		return finished;
	});
	Watch watch{key, 0, {}};
	if (!show(watch, *item, true)) watches.push_back(std::move(watch));
	if (watches.empty()) watches_.erase(id);
}

bool DelegationService::show(Watch& watch, const delegation::Delegation& item, bool first) {
	bool finished = true;
	watch.shown_at = item.updated_at;
	watch.shown = item.progress;
	const Json data{{"delegation", delegation_json(item)}};
	const auto done = [](portus::ChainChange change) {
		if (change != portus::ChainChange::ok) throw std::logic_error("delegation watch: the chain refused a step");
	};
	chains_.advance(watch.key, [&](portus::ChainTree& tree, std::int64_t now) {
		if (first) done(tree.start(watch.key.call, now));
		else if (tree.finished() || tree.cancel_requested()) return;	//取消の後には足せない。根は stop_watch が終える
		done(tree.set_data(to_portus(data), now));
		//data だけの変化は送られないので、変わった事を 1 つの単位として残す。足せる数を使い切ったら、終わりだけを送る
		if (!first && tree.units_left() > 0) {
			portus::UnitSpec spec;
			spec.name = "changed";
			spec.key = std::string(delegation::name_of(item.progress.state));
			spec.required = false;
			spec.start = true;
			const auto added = tree.add(watch.key.call, spec, now);
			done(added.change);
			done(tree.set_result(added.unit, to_portus(data)));
			done(tree.finish(added.unit, now, portus::UnitEffect::none));
		}
		if (item.progress.final) done(tree.finish(watch.key.call, now, portus::UnitEffect::none));
		finished = tree.finished();
	});
	return finished;
}

void DelegationService::changed(const delegation::Delegation& item) {
	const std::lock_guard lock(mutex_);
	const auto found = watches_.find(item.id);
	if (found == watches_.end()) return;
	std::erase_if(found->second, [&](Watch& watch) {
		//見守りを始めたときに、もう新しい姿を見せていた
		if (item.updated_at < watch.shown_at || item.progress == watch.shown) return false;
		return show(watch, item, false);
	});
	if (found->second.empty()) watches_.erase(found);
}

void DelegationService::stop_watch(const portus::ChainKey& key) {
	chains_.advance(key, [&](portus::ChainTree& tree, std::int64_t now) { (void)tree.confirm_cancelled(key.call, portus::UnitEffect::none, now); });
}

} // namespace concordia::chain
