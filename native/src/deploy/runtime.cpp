// Domain: service-deployed-notify
// 配備とリリースの知らせの I/O の側 (P7g)。説明は runtime.hpp。
#include "deploy/runtime.hpp"

#include "shared/repo_origin.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <fstream>
#include <sstream>
#include <stdexcept>

namespace concordia::deploy {

using lapilli::json::Json;

namespace {

constexpr std::chrono::milliseconds kRevisorTimeout{10000};
constexpr std::chrono::milliseconds kWebhookTimeout{15000};

lapilli::http::ClientResponse revisor_get(const HttpFetch& fetch, const std::string& url) {
	lapilli::http::ClientRequest request;
	request.method = "GET";
	request.url = url;
	request.headers.emplace_back("x-concordia-actor", "concordia");
	request.timeout = kRevisorTimeout;
	return fetch(request);
}

} // namespace

std::optional<std::string> read_discord_setting(const std::optional<std::string>& stored, const shared::SecretBox* box) {
	if (!stored || stored->empty()) return std::nullopt;
	if (!shared::is_encrypted(*stored)) return stored;
	if (!box) return std::nullopt;
	try {
		auto plain = box->decrypt(*stored);
		if (!plain || plain->empty()) return std::nullopt;
		return plain;
	} catch (const std::exception&) {
		return std::nullopt;
	}
}

bool authorize_excubitor(const std::optional<std::string>& presented, const std::optional<std::string>& expected, bool loopback_host, bool public_side) {
	if (expected && !expected->empty()) return presented && *presented == *expected;
	return loopback_host && !public_side;
}

std::optional<RevisorChanges> parse_revisor_changes(const Json& body) {
	if (!body.is_object()) return std::nullopt;
	const auto prs = body.find("pullRequests");
	const auto notice = body.find("notice");
	if (prs == body.end() || !prs->is_array() || notice == body.end() || !notice->is_string()) return std::nullopt;
	RevisorChanges out{prs->size(), notice->get<std::string>()};
	for (const auto& pr : *prs) {
		if (pr.is_object() && pr.contains("number") && pr.at("number").is_number_integer()) out.numbers.push_back(std::to_string(pr.at("number").get<std::int64_t>()));
	}
	return out;
}

std::optional<RevisorChanges> fetch_revisor_changes(const HttpFetch& fetch, const std::string& base_url, const std::string& repository,
	const std::string& from, const std::string& to) {
	try {
		const auto listed = revisor_get(fetch, base_url + "/v1/repositories");
		if (!listed.ok()) return std::nullopt;
		const auto body = lapilli::json::parse(listed.body);
		const auto rows = body.is_object() ? body.find("repositories") : body.end();
		if (!body.is_object() || rows == body.end() || !rows->is_array()) return std::nullopt;
		const auto origin = lapilli::text::ascii_lower(shared::normalize_repo_origin(repository));
		std::optional<std::string> id;
		for (const auto& row : *rows) {
			if (!row.is_object()) continue;
			const auto repo = row.find("repository");
			const std::string value = repo != row.end() && repo->is_string() ? repo->get<std::string>() : std::string();
			if (lapilli::text::ascii_lower(shared::normalize_repo_origin(value)) != origin) continue;
			const auto raw = row.find("id");
			if (raw == row.end() || raw->is_null()) return std::nullopt;
			if (raw->is_string()) {
				id = raw->get<std::string>();
			} else if (raw->is_number()) {
				id = lapilli::json::number_to_js_string(raw->get<double>());
			} else {
				return std::nullopt;
			}
			break;
		}
		if (!id) return std::nullopt;
		const auto url = base_url + "/v1/repositories/" + lapilli::url::encode_uri_component(*id) + "/changes?from=" +
			lapilli::url::encode_uri_component(from) + "&to=" + lapilli::url::encode_uri_component(to);
		const auto changes = revisor_get(fetch, url);
		if (!changes.ok()) return std::nullopt;
		return parse_revisor_changes(lapilli::json::parse(changes.body));
	} catch (const std::exception&) {
		return std::nullopt;
	}
}

void post_webhook(const HttpFetch& fetch, const std::string& url, const std::string& content, bool slack) {
	lapilli::http::ClientRequest request;
	request.method = "POST";
	request.url = url;
	request.headers.emplace_back("content-type", "application/json");
	request.timeout = kWebhookTimeout;
	const Json body = slack ? Json{{"text", sanitize_slack_mentions(content)}}
							: Json{{"content", content}, {"allowed_mentions", Json{{"parse", Json::array()}}}};
	request.body = body.dump();
	const auto response = fetch(request);
	if (!response.ok()) throw std::runtime_error("deployment webhook rejected request (" + std::to_string(response.status) + ")");
}

DeployNoticeRuntime::DeployNoticeRuntime(DeployRuntimeOptions options) : options_(std::move(options)) {
	if (!options_.discord_config) throw std::invalid_argument("deploy notices need discord_config");
	if (!options_.ledgers) throw std::invalid_argument("deploy notices need the ledgers");
	if (!options_.fetch) options_.fetch = [](const lapilli::http::ClientRequest& r) { return lapilli::http::fetch(r); };
}

void DeployNoticeRuntime::warn(const std::string& message) const {
	if (options_.log) options_.log(message);
}

std::optional<std::string> DeployNoticeRuntime::discord_setting(const std::string& key) const {
	return read_discord_setting(options_.discord_config->get(key), options_.box);
}

std::optional<std::string> DeployNoticeRuntime::dispatch_token() const { return options_.discord_config->get(kDispatchTokenKey); }

std::optional<std::string> DeployNoticeRuntime::webhook_url(const std::string& name) const {
	std::optional<std::string> encrypted;
	if (name == "discord") {
		encrypted = options_.discord_config->get(kDeployWebhookKey);
	} else if (name == "slack" && options_.slack_config) {
		encrypted = options_.slack_config(kDeployWebhookKey);
	}
	//TS 版と同じく暗号文だけを復号する (平文・読めない値は無いものとする)
	if (!encrypted || encrypted->empty() || !shared::is_encrypted(*encrypted) || !options_.box) return std::nullopt;
	try {
		return options_.box->decrypt(*encrypted);
	} catch (const std::exception&) {
		return std::nullopt;
	}
}

std::vector<NotifyTarget> DeployNoticeRuntime::hq_deploy_targets() const {
	std::vector<NotifyTarget> targets;
	if (discord_setting(kDeployChannelKey)) targets.push_back({"cc-channel", ""});
	if (const auto stored = options_.discord_config->get(kDeployWebhookKey); stored && !stored->empty()) targets.push_back({"discord", "discord"});
	if (options_.slack_config) {
		if (const auto stored = options_.slack_config(kDeployWebhookKey); stored && !stored->empty()) targets.push_back({"slack", "slack"});
	}
	return targets;
}

std::vector<NotifyTarget> DeployNoticeRuntime::hq_release_targets() const {
	if (discord_setting(kReleaseChannelKey)) return {{"cc-channel", ""}};
	return {};
}

void DeployNoticeRuntime::post_channel(const std::string& key, const std::string& label, const std::string& content) const {
	const auto channel = discord_setting(key);
	if (!channel) throw std::runtime_error(label + " Discord channel is not configured");
	if (!options_.rest) throw std::runtime_error("Discord bot token is not configured");
	const auto sent = options_.rest->send_message(*channel, content);
	if (!sent.ok) {
		if (sent.status == 0) throw std::runtime_error(label + " Discord channel request failed: " + sent.error);
		throw std::runtime_error(label + " Discord channel rejected request (" + std::to_string(sent.status) + ")");
	}
}

void DeployNoticeRuntime::post_subsidiary_channel(const std::string& channel_id, const std::optional<std::string>& bot_token_enc, const std::string& content) const {
	std::optional<std::string> token;
	if (bot_token_enc && shared::is_encrypted(*bot_token_enc)) token = read_discord_setting(bot_token_enc, options_.box);
	if (!(token && options_.rest_for_token) && !options_.rest) {
		throw std::runtime_error("subsidiary deployment channel has no bot credential (subsidiary token unset and HQ bot token unavailable)");
	}
	const auto sent = token && options_.rest_for_token ? options_.rest_for_token(*token).send_message(channel_id, content) : options_.rest->send_message(channel_id, content);
	if (sent.ok) return;
	if (sent.status == 0) throw std::runtime_error("subsidiary deployment channel request failed: " + sent.error);
	throw std::runtime_error("subsidiary deployment channel rejected request (" + std::to_string(sent.status) + ")");
}

void DeployNoticeRuntime::post_deploy_channel(const std::string& content) const { post_channel(kDeployChannelKey, "deployment", content); }

bool DeployNoticeRuntime::post_system_channel(const std::string& content) const {
	const auto channel = discord_setting(kSystemChannelKey);
	if (!channel || !options_.rest) return false;
	const auto sent = options_.rest->send_message(*channel, content);
	if (!sent.ok) throw std::runtime_error("system Discord channel rejected request (" + std::to_string(sent.status) + ")");
	return true;
}

DeliveryPorts DeployNoticeRuntime::deploy_ports() const {
	DeliveryPorts ports;
	const auto webhook = [this](const std::string& name, const std::string& content, bool slack) {
		const auto url = webhook_url(name);
		if (!url) throw std::runtime_error("deployment webhook is not configured: " + name);
		post_webhook(options_.fetch, *url, content, slack);
	};
	ports.discord = [webhook](const std::string& name, const std::string& content) { webhook(name, content, false); };
	ports.slack = [webhook](const std::string& name, const std::string& content) { webhook(name, content, true); };
	ports.cc_channel = [this](const std::string& content) { post_deploy_channel(content); };
	ports.subsidiary_channel = [this](const std::string& channel_id, const std::optional<std::string>& token, const std::string& content) {
		post_subsidiary_channel(channel_id, token, content);
	};
	return ports;
}

DeliveryPorts DeployNoticeRuntime::release_ports() const {
	DeliveryPorts ports;
	//リリースの知らせは名前付き webhook を宛先に持たない (口だけ埋める。TS 版の webhookUrl: () => null)
	ports.discord = [](const std::string& name, const std::string&) { throw std::runtime_error("deployment webhook is not configured: " + name); };
	ports.slack = ports.discord;
	ports.cc_channel = [this](const std::string& content) { post_channel(kReleaseChannelKey, "release", content); };
	ports.subsidiary_channel = [this](const std::string& channel_id, const std::optional<std::string>& token, const std::string& content) {
		post_subsidiary_channel(channel_id, token, content);
	};
	return ports;
}

DeploymentLookup DeployNoticeRuntime::deployment_lookup() const {
	DeploymentLookup lookup;
	lookup.hq_targets = [this] { return hq_deploy_targets(); };
	lookup.find_project = [this](const std::string& code) -> std::optional<DeployProject> {
		if (!options_.projects) return std::nullopt;
		auto row = options_.projects->find_by_code(code);
		if (!row) {
			const auto rows = options_.projects->list();
			std::vector<ProjectRowLike> like;
			like.reserve(rows.size());
			for (const auto& r : rows) like.push_back({r.code, r.project, r.repo_origin});
			const auto index = match_project_row(like, code);
			if (index) row = rows[*index];
		}
		if (!row) return std::nullopt;
		return DeployProject{row->repo_origin,
			deploy_targets(row->project, row->deploy_notify, row->deploy_notification, row->revisor_workflow, hq_deploy_targets(), options_.subsidiaries), row->code};
	};
	lookup.resolved_reports = resolved_reports_;
	lookup.changes = [this](const std::string& repository, const std::string& from, const std::string& to) -> std::optional<RevisorChanges> {
		if (!options_.revisor_base_url) return std::nullopt;
		std::string base;
		try {
			base = options_.revisor_base_url();
		} catch (const std::exception& error) {
			warn(std::string("service-deployed: revisor is not reachable: ") + error.what());
			return std::nullopt;
		}
		return fetch_revisor_changes(options_.fetch, base, repository, from, to);
	};
	return lookup;
}

DeploymentOutcome DeployNoticeRuntime::service_deployed(const ServiceDeployedEvent& event) {
	auto* ledgers = options_.ledgers;
	return handle_service_deployment(event, ledgers->deployment(event.code, event.current_hash), deployment_lookup(), deploy_ports());
}

ReleaseOutcome DeployNoticeRuntime::release_published(const ReleasePublishedEvent& event) {
	auto* ledgers = options_.ledgers;
	const auto targets = [this](const std::string& repository) {
		std::optional<ReleaseProject> project;
		if (options_.projects) {
			if (const auto row = options_.projects->find_by_repo_origin(repository)) project = ReleaseProject{row->project, row->release_notification, row->revisor_workflow};
		}
		return release_targets(project, hq_release_targets(), options_.subsidiaries);
	};
	return handle_release_published(event, ledgers->release(event.repository, event.tag), targets, release_ports());
}

DeployNoticeRuntime::ServiceNotice DeployNoticeRuntime::service_notice(const std::string& sender, const std::string& sender_name, const std::string& notice_id,
	const std::string& text) {
	if (!discord_setting(kSystemChannelKey) || !options_.rest) return ServiceNotice::Unconfigured;
	const std::string kTarget = "system-channel";
	const auto ledger = options_.ledgers->service(sender, notice_id);
	if (!ledger.begin({kTarget})) return ServiceNotice::Duplicate;
	try {
		if (!post_system_channel(neutralize_package_update_text("📨 " + sender_name + ": " + text))) throw std::runtime_error("system Discord channel is not configured");
		ledger.delivered(kTarget);
	} catch (...) {
		ledger.end();
		throw;
	}
	ledger.end();
	return ServiceNotice::Delivered;
}

bool DeployNoticeRuntime::deploy_channel_configured() const { return discord_setting(kDeployChannelKey).has_value(); }

PackageUpdateOutcome DeployNoticeRuntime::package_updates(const PackageUpdateEvent& event) {
	auto* ledgers = options_.ledgers;
	PackageUpdateLedgerPorts ledger;
	ledger.claim = [ledgers](const std::string& run_id, std::size_t index) { return ledgers->claim_package_update(run_id, index); };
	ledger.release = [ledgers](const std::string& run_id, std::size_t index) { ledgers->release_package_update(run_id, index); };
	return handle_package_updates(event, ledger, [this](const std::string& content) { post_deploy_channel(content); });
}

bool DeployNoticeRuntime::report_self_deployment(const std::optional<std::string>& current_hash, const std::string& version, const std::string& started_at) {
	const auto previous = options_.ledgers->latest_deployment_hash(kSelfServiceCode);
	const auto event = self_deployment_event(current_hash, previous, version, started_at);
	if (event) {
		const auto outcome = service_deployed(*event);
		if (!outcome.results.failed.empty()) warn("self deployment delivery partially failed: " + delivery_results_json(outcome.results.failed).dump());
	}
	warn(std::string("self deployment ") + (event ? "reported" : "unchanged") + " previous=" + previous.value_or("-") + " current=" +
		current_hash.value_or("-"));
	return event.has_value();
}

std::string read_package_version(const std::string& package_json_path) {
	std::ifstream in(package_json_path, std::ios::binary);
	if (!in) return "dev";
	std::stringstream buffer;
	buffer << in.rdbuf();
	const auto parsed = lapilli::json::try_parse(buffer.str());
	if (!parsed || !parsed->is_object()) return "dev";
	const auto version = parsed->find("version");
	if (version == parsed->end() || !version->is_string() || version->get<std::string>().empty()) return "dev";
	return version->get<std::string>();
}

} // namespace concordia::deploy
