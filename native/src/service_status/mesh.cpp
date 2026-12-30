// Domain: service-status
// @spec 子会社別のサービス稼働チャンネル
#include "service_status/mesh.hpp"

#include <lapilli/text.hpp>

#include <map>
#include <set>

namespace concordia::service_status {

using lapilli::Json;

namespace {

[[noreturn]] void invalid() {
	throw MeshError("invalid_mesh");
}

const Json& field(const Json& object, const char* key) {
	const auto it = object.find(key);
	if (it == object.end()) invalid();
	return *it;
}

//z.string().min(min).max(max) (長さは UTF-16 の単位で数える)
std::string string_field(const Json& object, const char* key, std::size_t min, std::size_t max) {
	const Json& value = field(object, key);
	if (!value.is_string()) invalid();
	auto text = value.get<std::string>();
	if (!lapilli::text::is_valid_utf8(text)) invalid();
	const auto length = lapilli::text::js_length(text);
	if (length < min || length > max) invalid();
	return text;
}

std::optional<std::string> nullable_string(const Json& object, const char* key, std::size_t min, std::size_t max, bool optional) {
	const auto it = object.find(key);
	if (it == object.end()) {
		if (optional) return std::nullopt;
		invalid();
	}
	if (it->is_null()) return std::nullopt;
	return string_field(object, key, min, max);
}

bool bool_field(const Json& object, const char* key) {
	const Json& value = field(object, key);
	if (!value.is_boolean()) invalid();
	return value.get<bool>();
}

double number_field(const Json& value) {
	if (!value.is_number()) invalid();
	return lapilli::json::js_number_value(value);
}

std::optional<double> nullable_nonnegative(const Json& object, const char* key) {
	const Json& value = field(object, key);
	if (value.is_null()) return std::nullopt;
	const double number = number_field(value);
	if (!(number >= 0)) invalid();
	return number;
}

const Json& array_field(const Json& object, const char* key, std::size_t max) {
	const Json& value = field(object, key);
	if (!value.is_array() || value.size() > max) invalid();
	return value;
}

struct Peer {
	std::string id;
	std::string name;
	bool enabled = false;
};

Peer parse_peer(const Json& raw) {
	if (!raw.is_object()) invalid();
	Peer peer;
	peer.id = string_field(raw, "id", 1, 200);
	//z.string().trim().min(1).max(200): 前後の空白を落としてから長さを見る
	const Json& name = field(raw, "name");
	if (!name.is_string()) invalid();
	peer.name = lapilli::text::js_trim(name.get<std::string>());
	if (!lapilli::text::is_valid_utf8(peer.name)) invalid();
	const auto length = lapilli::text::js_length(peer.name);
	if (length < 1 || length > 200) invalid();
	peer.enabled = bool_field(raw, "enabled");
	return peer;
}

struct Node {
	std::string node;
	std::optional<std::string> peer_id;
	bool is_self = false;
	std::string status;
	bool stale = false;
	std::optional<double> scan_completed_at;
};

Health parse_health(const Json& object) {
	const Json& value = field(object, "health");
	if (!value.is_string()) invalid();
	const auto text = value.get<std::string>();
	if (text == "up") return Health::up;
	if (text == "down") return Health::down;
	if (text == "unknown") return Health::unknown;
	if (text == "unmonitored") return Health::unmonitored;
	invalid();
}

} // namespace

StatusSnapshot parse_mesh(const Json& raw) {
	if (!raw.is_object()) invalid();
	std::vector<Peer> peers;
	if (const auto it = raw.find("registered_peers"); it != raw.end()) {
		if (!it->is_array() || it->size() > 256) invalid();
		for (const auto& item : *it) peers.push_back(parse_peer(item));
	}
	const double generated_at = number_field(field(raw, "generated_at"));
	if (!(generated_at >= 0)) invalid();
	const double stale_after_ms = number_field(field(raw, "stale_after_ms"));
	if (!(stale_after_ms > 0) || stale_after_ms > 7.0 * 24 * 60 * 60 * 1000) invalid();

	std::vector<Node> nodes;
	for (const auto& item : array_field(raw, "nodes", 256)) {
		if (!item.is_object()) invalid();
		Node node;
		node.node = string_field(item, "node", 1, 200);
		node.peer_id = nullable_string(item, "peer_id", 1, 200, false);
		node.is_self = bool_field(item, "is_self");
		node.status = string_field(item, "status", 0, 50);
		node.stale = bool_field(item, "stale");
		node.scan_completed_at = nullable_nonnegative(item, "scan_completed_at");
		nodes.push_back(std::move(node));
	}

	struct CoverageNode {
		std::string node;
		bool covered = false;
		Health health = Health::unknown;
		std::optional<double> checked_at;
		bool stale = false;
	};
	struct Coverage {
		std::string code;
		std::string name;
		std::optional<std::string> project_code;
		std::optional<std::string> repository;
		std::vector<CoverageNode> nodes;
	};
	std::vector<Coverage> coverage;
	for (const auto& item : array_field(raw, "coverage", 2048)) {
		if (!item.is_object()) invalid();
		Coverage row;
		row.code = string_field(item, "code", 1, 200);
		row.name = string_field(item, "name", 1, 500);
		row.project_code = nullable_string(item, "project_code", 0, 200, false);
		row.repository = nullable_string(item, "repository", 0, 1000, true);
		for (const auto& raw_node : array_field(item, "nodes", 256)) {
			if (!raw_node.is_object()) invalid();
			CoverageNode node;
			node.node = string_field(raw_node, "node", 1, 200);
			node.covered = bool_field(raw_node, "covered");
			node.health = parse_health(raw_node);
			node.checked_at = nullable_nonnegative(raw_node, "checked_at");
			node.stale = bool_field(raw_node, "stale");
			row.nodes.push_back(std::move(node));
		}
		coverage.push_back(std::move(row));
	}

	//ここから TS 版の判定と同じ順で拒む
	std::map<std::string, const Peer*> registered;
	for (const auto& peer : peers) registered[peer.id] = &peer;
	if (registered.size() != peers.size()) throw MeshError("ambiguous_registered_site");
	std::set<std::string> node_names;
	for (const auto& node : nodes) node_names.insert(node.node);
	if (node_names.size() != nodes.size()) throw MeshError("ambiguous_site_identity");

	StatusSnapshot snapshot;
	snapshot.generated_at = generated_at;
	snapshot.stale_after_ms = stale_after_ms;
	for (const auto& node : nodes) {
		const Peer* peer = nullptr;
		if (node.peer_id) {
			const auto it = registered.find(*node.peer_id);
			if (it != registered.end()) peer = it->second;
		}
		if (!node.is_self && (peer == nullptr || !peer->enabled)) throw MeshError("registered_site_unavailable");
		StatusSite site;
		site.id = node.is_self ? "self" : "peer:" + (node.peer_id ? *node.peer_id : std::string("null"));
		site.name = node.is_self ? node.node : peer->name;
		site.self = node.is_self;
		site.connected = node.status == "up";
		site.stale = node.stale || !node.scan_completed_at || *node.scan_completed_at > generated_at ||
			generated_at - *node.scan_completed_at > stale_after_ms;
		snapshot.sites.push_back(std::move(site));
	}
	std::set<std::string> site_ids;
	for (const auto& site : snapshot.sites) {
		if (site.id == "peer:null") throw MeshError("ambiguous_site_identity");
		site_ids.insert(site.id);
	}
	if (site_ids.size() != snapshot.sites.size()) throw MeshError("ambiguous_site_identity");

	//観測は表示名ではなく観測したホスト名で結ぶ
	std::map<std::string, const StatusSite*> site_by_node;
	for (std::size_t i = 0; i < nodes.size(); ++i) site_by_node[nodes[i].node] = &snapshot.sites[i];
	std::set<std::string> service_keys;
	for (const auto& row : coverage) {
		for (const auto& node : row.nodes) {
			const auto it = site_by_node.find(node.node);
			if (it == site_by_node.end() || !node.covered) continue;
			const StatusSite& site = *it->second;
			std::string key = site.id;
			key.push_back('\0');
			key += row.code;
			if (service_keys.count(key) != 0) throw MeshError("ambiguous_service_identity");
			if (snapshot.services.size() >= 1000) throw MeshError("service_status_too_large");
			service_keys.insert(std::move(key));
			StatusService service;
			service.site_id = site.id;
			service.code = row.code;
			service.name = row.name;
			service.project = row.project_code;
			service.repository = row.repository;
			service.state = node.stale ? Health::unknown : node.health;
			service.checked_at = node.checked_at;
			snapshot.services.push_back(std::move(service));
		}
	}
	return snapshot;
}

} // namespace concordia::service_status
