// Domain: execution-worker
// @implements SPEC-CC-WORKER-GATE-IDENTITY
#include "worker/identity.hpp"

#include "chain/run_relay_contract.hpp"
#include "worker/secret_file.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/fs.hpp>
#include <lapilli/json.hpp>

#include <exception>
#include <filesystem>
#include <system_error>
#include <utility>

namespace concordia::worker {

using lapilli::Json;
using lapilli::crypto::base64url_decode;
using lapilli::crypto::base64url_encode;
using namespace worker_gate;

namespace {

constexpr std::size_t kMaxFile = std::size_t{64} * 1024;

std::string text(const Json& object, const char* name) {
	const auto it = object.find(name);
	return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}
std::int64_t whole(const Json& object, const char* name) {
	const auto it = object.find(name);
	return it != object.end() && it->is_number_integer() ? it->get<std::int64_t>() : 0;
}

} // namespace

std::expected<Identity, std::string> read_identity_file(const std::string& path) {
	std::string raw;
	try {
		raw = lapilli::fs::read_file_or_throw(lapilli::fs::from_utf8(path), kMaxFile);
	} catch (const std::exception&) {
		return std::unexpected("この機械はまだ登録されていない (concordia-worker setup)");
	}
	const auto body = lapilli::json::try_parse(raw);
	lapilli::crypto::cleanse(raw);
	if (!body || !body->is_object() || whole(*body, "version") != 1) return std::unexpected("登録のファイルの形が違う");
	const auto url = parse_gate_url(text(*body, "url"));
	auto key = PrivateKey::from_seed(base64url_decode(text(*body, "key")).value_or(""));
	auto control = base64url_decode(text(*body, "control"));
	Identity out{.control = url.value_or(GateUrl{}), .node = text(*body, "node"), .key = key ? std::move(*key) : PrivateKey::generate(),
		.control_key = control.value_or("")};
	if (!url || !key || !control || control->size() != 32 || !chain::is_worker_name(out.node)) return std::unexpected("登録のファイルの形が違う");
	return out;
}

void write_identity_file(const std::string& path, const Identity& identity) {
	auto text = lapilli::json::stringify(Json{{"version", 1}, {"url", identity.control.base}, {"node", identity.node},
		{"key", base64url_encode(identity.key.seed())}, {"control", base64url_encode(identity.control_key)}});
	write_secret_file(path, text);
	lapilli::crypto::cleanse(text);
}

std::expected<Identity, std::string> set_up(const std::string& path, const std::string& line, bool new_key) {
	const auto invitation = parse_invitation(line);
	if (!invitation || !chain::is_worker_name(invitation->worker)) return std::unexpected("つなぎ先の案内の形が違う。管制の画面の 1 行を、そのまま貼る");
	const auto before = read_identity_file(path);
	std::error_code ignored;
	//読めない身元を黙って作り直すと、登録した鍵が失われる
	if (!before && !new_key && std::filesystem::exists(lapilli::fs::from_utf8(path), ignored)) return std::unexpected(before.error() + "。作り直すなら setup --new-key");
	if (before && !new_key && before->node != invitation->worker) return std::unexpected("この機械は " + before->node + " として作ってある。名前を替えるなら setup --new-key");
	Identity out{.control = *parse_gate_url(invitation->url), .node = invitation->worker, .key = before && !new_key ? before->key : PrivateKey::generate(), .control_key = invitation->control_key};
	write_identity_file(path, out);
	return out;
}

} // namespace concordia::worker
