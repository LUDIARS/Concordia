#include "notify/status_channel.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <stdexcept>

namespace concordia::notify {

using lapilli::json::Json;
namespace ss = service_status;

ss::StatusChannelPort discord_status_port(const DiscordRest& rest, std::string channel_id) {
	ss::StatusChannelPort port;
	port.send = [&rest, channel_id](const std::string& content, const std::string& nonce) {
		const auto sent = rest.send_quiet(channel_id, content, nonce);
		if (!sent.ok || !sent.id) throw std::runtime_error("status send failed: " + sent.error);
		return *sent.id;
	};
	port.edit = [&rest, channel_id](const std::string& id, const std::string& content) {
		const auto edited = rest.edit_message(channel_id, id, content);
		if (edited.outcome == DiscordEditOutcome::gone) return false;
		if (edited.outcome == DiscordEditOutcome::failed) throw std::runtime_error("status edit failed: " + edited.error);
		return true;
	};
	port.remove = [&rest, channel_id](const std::string& id) {
		const auto removed = rest.delete_message(channel_id, id);
		if (!removed.ok) throw std::runtime_error("status delete failed: " + removed.error);
	};
	port.find_nonce = [&rest, channel_id](const std::string& nonce) -> std::optional<std::string> {
		const auto me = rest.current_user_id();
		const auto messages = rest.recent_messages(channel_id, 100);
		if (!me || !messages) throw std::runtime_error("status channel history unavailable");
		for (const auto& message : *messages) {
			if (!message.is_object()) continue;
			const auto author = message.find("author");
			const auto id = message.find("id");
			const auto found = message.find("nonce");
			if (author == message.end() || !author->is_object() || id == message.end() || !id->is_string()) continue;
			const auto author_id = author->find("id");
			if (author_id == author->end() || *author_id != *me) continue;
			if (found == message.end() || !found->is_string() || *found != nonce) continue;
			return id->get<std::string>();
		}
		return std::nullopt;
	};
	return port;
}

ss::StatusStore discord_status_store(DiscordConfigRepository& config) {
	return ss::StatusStore{
		[&config](const std::string& key) { return config.get(key); },
		[&config](const std::string& key, const std::string& value) { config.set(key, value); },
	};
}

std::string headquarters_status_scope(const std::optional<ss::StatusProjection>& projection) {
	Json scope = Json::object();
	scope["policy"] = 1;
	scope["selection"] = nullptr;
	if (projection) {
		std::vector<std::string> sites;
		for (const auto& site : projection->sites) sites.push_back(site.id + "/" + site.name);
		std::vector<std::string> visible;
		for (const auto& service : projection->services) visible.push_back(ss::status_service_key(service.site_id, service.code));
		//JS の Array#sort (UTF-16 の順) に合わせる
		const auto js_less = [](const std::string& a, const std::string& b) { return lapilli::text::js_compare(a, b) < 0; };
		std::sort(sites.begin(), sites.end(), js_less);
		std::sort(visible.begin(), visible.end(), js_less);
		scope["sites"] = sites;
		scope["visible"] = visible;
	} else {
		scope["sites"] = nullptr;
		scope["visible"] = nullptr;
	}
	return lapilli::json::stringify(scope);
}

void refresh_status_channel(const StatusChannelPorts& ports) {
	std::optional<ss::StatusSnapshot> snapshot;
	try {
		snapshot = ports.read();
	} catch (const std::exception&) {
		ports.warn("service status observations unavailable");
	}
	std::optional<ss::StatusProjection> projection;
	if (snapshot) projection = ss::project_status(*snapshot, std::nullopt, ports.now());
	const auto scope = headquarters_status_scope(projection);
	//観測が読めないときに、見せる範囲の記録を消したり履歴を何度も消し直したりしない
	const auto previous = ports.config.get("service_status_effective_scope");
	const std::string effective = snapshot ? scope : previous.value_or(scope);
	try {
		ports.publisher.refresh(projection, effective);
		if (snapshot) ports.config.set("service_status_effective_scope", scope);
	} catch (const std::exception& error) {
		ports.warn(std::string("service status publish failed; inspect pending delivery/configuration (") + error.what() + ")");
	}
}

} // namespace concordia::notify
