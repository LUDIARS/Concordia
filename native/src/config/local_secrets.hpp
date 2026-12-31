// Domain: configuration
#pragma once
#include "config/env.hpp"
#include <memory>

namespace concordia::config {

class PrivateDirectory;

// Only the parent uses this overlay. Never put generated values into the process environment.
class ParentEnv final : public Env {
public:
	ParentEnv();
	~ParentEnv() override;
	// True for an offline command. Hold the exclusive directory lock through shutdown.
	bool prepare(int argc, char** argv);
	std::optional<std::string> get(std::string_view name) const override;
	std::vector<std::string> names() const override { return process_.names(); }
	std::optional<std::string> take(std::string_view name);
private:
	ProcessEnv process_;
	std::unique_ptr<PrivateDirectory> directory_;
	std::map<std::string, std::string, std::less<>> generated_;
};

} // namespace concordia::config
