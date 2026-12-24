// Domain: taskflow
// Actio の口の組み立て。説明は runtime.hpp。
#include "actio/runtime.hpp"

#include <chrono>

namespace concordia::actio {

Runtime::Runtime(RuntimeOptions options) : options_(std::move(options)) {
	auto configured = read_bindings(options_.env);
	TransportOptions transport;
	const auto* excubitor = options_.excubitor;
	transport.find = [excubitor](std::int64_t timeout_ms) -> std::optional<excubitor::Service> {
		if (!excubitor) throw std::runtime_error("Excubitor is not configured");
		return excubitor->find_service("actio", timeout_ms);
	};
	auto env = options_.env;
	transport.token = [env](const std::string& name) { return env(name.c_str()); };
	transport.fetch = options_.fetch;
	transport.log = options_.log;
	transport.warn = options_.warn;
	transport_ = std::make_unique<Transport>(std::move(transport));
	auto* raw_transport = transport_.get();
	projects_ = std::make_unique<CachedProjects>(
		[raw_transport] { return parse_actio_projects(raw_transport->request(local_access(), "GET", "/api/projects/cc")); },
		[] { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); });
	auto repositories = options_.repositories;
	auto* raw_projects = projects_.get();
	bindings_ = std::make_unique<BindingReader>(std::move(configured),
		[repositories] { return repositories ? repositories() : std::vector<RepositoryProject>{}; },
		[raw_projects] { return (*raw_projects)(); });
}

ActioRequest Runtime::request() {
	auto* transport = transport_.get();
	return [transport](const Binding& binding, const std::string& method, const std::string& path, const std::optional<lapilli::Json>& body) {
		return transport->request(binding, method, path, body);
	};
}

std::function<std::vector<Binding>(const std::optional<BindingScope>&)> Runtime::binding_reader() const {
	const auto* reader = bindings_.get();
	return [reader](const std::optional<BindingScope>& scope) { return (*reader)(scope); };
}

} // namespace concordia::actio
