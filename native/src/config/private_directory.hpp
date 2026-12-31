// Domain: configuration
#pragma once
#include <filesystem>
#include <memory>
#include <string>

namespace concordia::config {

// Single-writer directory. A new store must be created by this process.
class PrivateDirectory {
public:
	explicit PrivateDirectory(const std::filesystem::path& path, bool allow_create);
	~PrivateDirectory();
	bool created() const;
	std::string load() const;
	void commit(const std::string& bytes) const;
	void export_admin(const std::string& token) const;
private:
	struct State;
	std::unique_ptr<State> state_;
};

} // namespace concordia::config
