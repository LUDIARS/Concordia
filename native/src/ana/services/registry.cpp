// Domain: ana-engine
#include "ana/services/registry.hpp"

namespace concordia::ana {

void ServiceRegistry::add(ProviderEntry entry) {
	const std::scoped_lock lock(mutex_);
	auto service = entry.service;
	known_[service] = Known{std::move(entry), {}, "宣言をまだ取っていない"};
}

std::optional<ContractError> ServiceRegistry::refresh(const std::string& service, const Context& context) {
	const auto client = this->client(service);
	if (!client) return ContractError{"service", "登録が無い: " + service};
	const auto fail = [this, &service](std::string message) {
		const std::scoped_lock lock(mutex_);
		if (const auto found = known_.find(service); found != known_.end()) found->second.problem = message;
		return ContractError{service, std::move(message)};
	};
	const auto reply = client->describe({context, service, std::nullopt}, {});
	if (!reply) return fail("宣言を取れない: " + reply.error().message);
	auto catalog = parse_catalog(reply->data.catalog);
	if (!catalog) return fail("宣言を読めない: " + catalog.error().text());
	if (catalog->decl_rev != reply->data.decl_rev) return fail("宣言の内容と declRev が合わない");
	if (catalog->service != service) return fail("別のサービスの宣言: " + catalog->service);

	const std::scoped_lock lock(mutex_);
	const auto found = known_.find(service);
	if (found == known_.end()) return ContractError{service, "登録が無くなった"};
	Known& known = found->second;
	if (const auto before = catalogs_.find(known.decl_rev); before != catalogs_.end() && known.decl_rev != catalog->decl_rev) {
		if (catalog->revision <= before->second->revision) {
			known.problem = "内容が変わったのに revision が進んでいない";
			return ContractError{service, known.problem};
		}
		if (auto error = check_same_version_same_meaning(*before->second, *catalog)) {
			known.problem = error->text();
			return error;
		}
	}
	known.decl_rev = catalog->decl_rev;
	known.problem.clear();
	const auto decl_rev = catalog->decl_rev;
	catalogs_.try_emplace(decl_rev, std::make_shared<const Catalog>(std::move(*catalog)));
	return std::nullopt;
}

void ServiceRegistry::restore(Catalog catalog) {
	const std::scoped_lock lock(mutex_);
	const auto decl_rev = catalog.decl_rev;
	catalogs_.try_emplace(decl_rev, std::make_shared<const Catalog>(std::move(catalog)));
}

bool ServiceRegistry::allows(const ProviderEntry& entry, const std::string& project, const std::string& subject) {
	return entry.subjects.contains(subject) && (entry.projects.contains(project) || entry.projects.contains("*"));
}

std::expected<Pin, std::string> ServiceRegistry::resolve(const std::string& project, const std::string& subject) const {
	const std::scoped_lock lock(mutex_);
	std::optional<Pin> found;
	bool denied = false;
	for (const auto& [service, known] : known_) {
		const auto catalog = catalogs_.find(known.decl_rev);
		if (catalog == catalogs_.end()) continue;
		const Action* action = catalog->second->action(subject);
		if (action == nullptr) continue;
		//許可の有無にかかわらず、答えると言うものが 2 つあれば選ばない
		if (found || denied) return std::unexpected("答える提供者が 2 つ以上ある: " + subject);
		if (!allows(known.entry, project, subject)) {
			denied = true;
			continue;
		}
		found = Pin{service, subject, action->version, catalog->second->revision, catalog->second->decl_rev, 1};
	}
	if (denied) return std::unexpected("このプロジェクトには許していない: " + subject);
	if (!found) return std::unexpected("答える提供者が無い: " + subject);
	return *found;
}

std::shared_ptr<const Action> ServiceRegistry::action(const Pin& pin) const {
	const auto pinned = catalog(pin.decl_rev);
	if (!pinned || pinned->service != pin.service) return nullptr;
	const Action* action = pinned->action(pin.subject);
	if (action == nullptr || action->version != pin.version) return nullptr;
	return {pinned, action};	//宣言ごと生かしておく
}

std::shared_ptr<const Catalog> ServiceRegistry::catalog(const std::string& decl_rev) const {
	const std::scoped_lock lock(mutex_);
	const auto found = catalogs_.find(decl_rev);
	return found == catalogs_.end() ? nullptr : found->second;
}

std::shared_ptr<ProviderClient> ServiceRegistry::client(const std::string& service) const {
	const std::scoped_lock lock(mutex_);
	const auto found = known_.find(service);
	return found == known_.end() ? nullptr : found->second.entry.client;
}

bool ServiceRegistry::allows(const std::string& project, const Pin& pin) const {
	const std::scoped_lock lock(mutex_);
	const auto found = known_.find(pin.service);
	return found != known_.end() && allows(found->second.entry, project, pin.subject);
}

bool ServiceRegistry::approved_writes(const std::string& service) const {
	const std::scoped_lock lock(mutex_);
	const auto found = known_.find(service);
	return found != known_.end() && found->second.entry.approved_writes;
}

bool ServiceRegistry::registered_writes(const std::string& service) const {
	const std::scoped_lock lock(mutex_);
	const auto found = known_.find(service);
	return found != known_.end() && found->second.entry.registered_writes;
}

std::vector<ServiceRegistry::ServiceView> ServiceRegistry::services() const {
	const std::scoped_lock lock(mutex_);
	std::vector<ServiceView> out;
	for (const auto& [service, known] : known_) {
		const auto catalog = catalogs_.find(known.decl_rev);
		out.push_back({service, catalog == catalogs_.end() ? nullptr : catalog->second, known.entry.subjects, known.problem});
	}
	return out;
}

} // namespace concordia::ana
