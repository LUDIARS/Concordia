// Domain: configuration
#include "config/local_secrets.hpp"
#include "config/private_directory.hpp"
#include "shared/secret_box.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/fs.hpp>
#include <array>
#include <cstdlib>
#include <sstream>
#include <stdexcept>

namespace concordia::config {
namespace {
namespace fs = std::filesystem;
using lapilli::crypto::sha256_hex;
constexpr std::array names_in_order{"CONCORDIA_ADMIN_TOKEN", "CONCORDIA_SECRET_KEY", "CONCORDIA_SESSION_RUN_SECRET"};
constexpr auto directory_name = "CONCORDIA_LOCAL_SECRETS_DIR";

void require(bool ok) {
	if (!ok) throw std::runtime_error("invalid parent secret state");
}

bool present(const fs::path& path) {
	const auto type = fs::symlink_status(path).type();
	require(type == fs::file_type::regular || type == fs::file_type::not_found);
	return type == fs::file_type::regular;
}

fs::path absolute_file(const std::string& value) {
	auto path = lapilli::fs::from_utf8(value);
	require(path.is_absolute() && path.has_filename() && path.lexically_normal() == path);
	for (const auto& component : path) {
		require(component != "." && component != "..");
	}
	return path;
}

bool supplied(const char* key) {
#ifdef _WIN32
	std::size_t size = 0;
	require(getenv_s(&size, nullptr, 0, key) == 0);
	return size != 0;
#else
	return std::getenv(key) != nullptr;
#endif
}

using Slots = std::array<std::string, 3>;

Slots external_sources(const ProcessEnv& env) {
	Slots sources;
	for (std::size_t i = 0; i < sources.size(); ++i) {
		const auto name = names_in_order[i];
		if (auto value = env.get(name)) {
			require(i != 2 || value->size() >= 32);
			sources[i] = "env:" + sha256_hex(*value);
		} else {
			require(!supplied(name)); // empty input is a configuration error
		}
	}
	if (sources[1].empty() && present("concordia.secret.key")) {
		auto key = shared::resolve_secret_key(std::nullopt, "concordia.secret.key");
		require(key.has_value());
		sources[1] = "file:" + sha256_hex(*key);
		lapilli::crypto::cleanse(*key);
	}
	return sources;
}

std::string encode(const std::string& binding, const Slots& slots) {
	const auto body = "Cc1\n" + binding + "\n" + slots[0] + "\n" + slots[1] + "\n" + slots[2] + "\n";
	return body + sha256_hex(body) + "\n";
}

Slots decode(const std::string& bytes, const std::string& binding, const Slots& sources) {
	std::istringstream input(bytes);
	std::string field;
	std::getline(input, field);
	std::getline(input, field);
	Slots slots;
	for (std::size_t i = 0; i < slots.size(); ++i) {
		auto& slot = slots[i];
		std::getline(input, slot);
		if (!sources[i].empty()) require(slot == sources[i]);
		else if (i != 0 || slot != "revoked") {
			require(slot.size() == 64 && slot.find_first_not_of("0123456789abcdef") == std::string::npos);
		}
	}
	require(bytes == encode(binding, slots));
	return slots;
}

} // namespace

ParentEnv::ParentEnv() = default;
ParentEnv::~ParentEnv() {
	for (auto& entry : generated_) lapilli::crypto::cleanse(entry.second);
}

bool ParentEnv::prepare(int argc, char** argv) {
	const std::string_view op = argc > 1 ? argv[1] : "";
	const bool offline = op.starts_with("--local-admin-");
	const auto dir = process_.get(directory_name);
	if (!dir) {
		require(!offline && !supplied(directory_name));
		return false;
	}
	require(argc == 1 || (argc == 2 && offline));
	require(process_.get("CONCORDIA_MODE") == "org");
	const auto db = process_.get("CONCORDIA_DB_PATH").value();
	const auto epoch = process_.get("CONCORDIA_SESSION_RUN_EPOCH_PATH").value_or("");
	require(process_.get("CONCORDIA_SESSION_RUNS") != std::optional<std::string>("1") || !epoch.empty());
	const auto database = absolute_file(db);
	const auto storage = absolute_file(*dir);
	const auto binding = sha256_hex(sha256_hex(db) + sha256_hex(epoch) + sha256_hex(*dir));
	const auto sources = external_sources(process_);
	const auto has_data = [&] {
		const bool has_epoch = !epoch.empty() && present(absolute_file(epoch));
		if (present(database) || has_epoch) return true;
		for (auto suffix : {"-wal", "-shm", "-journal"}) {
			if (present(absolute_file(db + suffix))) return true;
		}
		return false;
	};
	const bool existing = has_data();
	const bool initialize = !offline && !existing && process_.get("CONCORDIA_DB_CREATE") == "1";
	directory_ = std::make_unique<PrivateDirectory>(storage, initialize);
	Slots slots;
	if (directory_->created()) {
		require(!has_data());
		slots = sources;
		for (auto& slot : slots) if (slot.empty()) slot = lapilli::crypto::random_hex(32);
		directory_->commit(encode(binding, slots));
	}
	slots = decode(directory_->load(), binding, sources);
	if (offline) {
		require(sources[0].empty());
		if (op == "--local-admin-export") {
			require(slots[0] != "revoked");
			directory_->export_admin(slots[0]);
		} else {
			require(op == "--local-admin-rotate" || op == "--local-admin-revoke");
			slots[0] = op == "--local-admin-revoke" ? "revoked" : lapilli::crypto::random_hex(32);
			directory_->commit(encode(binding, slots));
			require(directory_->load() == encode(binding, slots));
		}
		return true;
	}
	require(slots[0] != "revoked");
	for (std::size_t i = 0; i < slots.size(); ++i) {
		if (sources[i].empty()) generated_.emplace(names_in_order[i], std::move(slots[i]));
	}
	return false;
}

std::optional<std::string> ParentEnv::get(std::string_view name) const {
	const auto it = generated_.find(name);
	if (it != generated_.end()) return it->second;
	return process_.get(name);
}

std::optional<std::string> ParentEnv::take(std::string_view name) {
	const auto it = generated_.find(name);
	if (it == generated_.end()) return take_secret_env(name);
	auto result = std::move(it->second);
	generated_.erase(it);
	return result;
}

} // namespace concordia::config
