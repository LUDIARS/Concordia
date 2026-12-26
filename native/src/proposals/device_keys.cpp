// Domain: governance
#include "proposals/device_keys.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::proposals {

using lapilli::text::js_length;
using lapilli::text::js_trim;
using org::Tx;

namespace {

constexpr std::size_t kNameMax = 80;
constexpr std::size_t kKeyMax = 256;
constexpr int kNoticeEvery = 3;
constexpr const char* kSelect = "SELECT id,name,issued_at,revoked_at,last_used_at FROM owner_device_keys ";

std::string match(const std::vector<Json>& keys, const std::optional<std::string>& presented, std::string& matched) {
	if (std::none_of(keys.begin(), keys.end(), [](const Json& key) { return key.at("revoked_at").is_null(); })) return "no_active_keys";
	const auto supplied = js_trim(presented.value_or(""));
	if (supplied.empty()) return "missing";
	if (js_length(supplied) > kKeyMax) return "invalid";
	const auto hash = lapilli::crypto::sha256_hex(supplied);
	//途中で止めずに全部と比べる
	bool revoked = false;
	for (const auto& key : keys) {
		if (!lapilli::crypto::constant_time_equal(key.at("key_hash").get<std::string>(), hash)) continue;
		if (key.at("revoked_at").is_null()) matched = key.at("id").get<std::string>();
		else revoked = true;
	}
	return !matched.empty() ? "" : revoked ? "revoked" : "invalid";
}

} // namespace

DeviceKeys::DeviceKeys(org::Store& store, org::Clock clock, std::function<void(const std::string&)> notify)
	: store_(store), clock_(std::move(clock)), notify_(std::move(notify)) {}

std::vector<Json> DeviceKeys::list() const {
	return store_.read([](Tx& tx) { return tx.query(std::string(kSelect) + "ORDER BY issued_at DESC, id ASC"); });
}

DeviceKeys::Issued DeviceKeys::issue(const Json* raw) {
	const auto rejected = [](const char* message) { return ProposalError(400, Json{{"error", "invalid_owner_device_key_input"}, {"message", message}}); };
	if (!raw || !raw->is_string()) throw rejected("name must be a non-empty string");
	const auto name = js_trim(raw->get<std::string>());
	if (name.empty() || js_length(name) > kNameMax || has_control_char(name)) throw rejected("name must be 1..80 printable characters");
	auto id = clock_.new_uuid();
	std::erase(id, '-');
	id = "odk_" + id.substr(0, 16);
	Issued out;
	out.plaintext = lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(32));
	const auto now = clock_.now_ms();
	out.key = store_.write([&](Tx& tx) {
		tx.exec("INSERT INTO owner_device_keys(id,name,key_hash,issued_at,revoked_at,last_used_at) VALUES (?,?,?,?,NULL,NULL)",
			{id, name, lapilli::crypto::sha256_hex(out.plaintext), now});
		return tx.first(std::string(kSelect) + "WHERE id = ?", {id}).value();
	});
	return out;
}

Json DeviceKeys::revoke(const std::string& raw) {
	const auto id = js_trim(raw);
	const auto now = clock_.now_ms();
	auto row = store_.write([&](Tx& tx) {
		tx.exec("UPDATE owner_device_keys SET revoked_at = COALESCE(revoked_at, ?) WHERE id = ?", {now, id});
		return tx.first(std::string(kSelect) + "WHERE id = ?", {id});
	});
	if (!row) throw ProposalError(404, Json{{"error", "owner_device_key_not_found"}});
	return *row;
}

std::optional<std::string> DeviceKeys::reject(const std::optional<std::string>& presented, const std::string& endpoint) {
	const auto keys = store_.read([](Tx& tx) { return tx.query("SELECT id,key_hash,revoked_at FROM owner_device_keys"); });
	std::string matched;
	const auto reason = match(keys, presented, matched);
	int count = 0;
	{
		const std::lock_guard lock(mutex_);
		if (reason.empty()) failures_ = 0;
		else if (reason == "invalid" || reason == "revoked") count = ++failures_;
	}
	if (reason.empty()) {
		try {
			const auto now = clock_.now_ms();
			store_.write([&](Tx& tx) { return tx.exec("UPDATE owner_device_keys SET last_used_at = ? WHERE id = ? AND revoked_at IS NULL", {now, matched}); });
		} catch (const std::exception&) {
			//最後に使った時刻が書けなくても、確かめた操作は通す
		}
		return std::nullopt;
	}
	if (notify_ && count > 0 && count % kNoticeEvery == 0) {
		try {
			notify_("[owner-widget] 端末の鍵の照合が連続 " + std::to_string(count) + " 回失敗しました (reason=" + reason + ", endpoint=" + endpoint + ")");
		} catch (const std::exception&) {
			//知らせが出せなくても断る答えは同じ
		}
	}
	return reason;
}

} // namespace concordia::proposals
