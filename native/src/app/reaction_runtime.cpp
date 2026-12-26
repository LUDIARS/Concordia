// Domain: runtime-orchestration
#include "app/reaction_runtime.hpp"

#include "admin/admin_settings.hpp"
#include "pr/local_listing.hpp"
#include "reactions/policy.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <lapilli/text.hpp>

#include <set>

namespace concordia::app {

using lapilli::json::Json;

namespace {

constexpr const char* kReactionsTable = R"SQL(
CREATE TABLE chat_message_reactions (
    id               INTEGER PRIMARY KEY AUTOINCREMENT,
    message_id       INTEGER NOT NULL,
    discord_user_id  TEXT NOT NULL,
    kind             TEXT NOT NULL,
    ts               INTEGER NOT NULL,
    UNIQUE (message_id, discord_user_id, kind)
);
CREATE INDEX idx_chat_message_reactions_message ON chat_message_reactions(message_id);
)SQL";

lapilli::sqlite::Database prepared(lapilli::sqlite::Database db) {
	org::ensure_table(db, "chat_message_reactions", kReactionsTable);
	return db;
}

std::string reaction_kind(const std::string& emoji) {
	static const std::set<std::string> kFine = {"👍", "✅", "❤️", "♥️", "💖", "🩷", "❤", "🟢"};
	static const std::set<std::string> kBad = {"👎", "❌", "🟥", "💢"};
	return kFine.contains(emoji) ? "fine" : kBad.contains(emoji) ? "bad" : "raw:" + emoji;
}

std::string text_at(const Json& data, const char* key) {
	return data.contains(key) && data.at(key).is_string() ? data.at(key).get<std::string>() : std::string();
}

std::string clip(const std::string& text, std::size_t max) {
	return lapilli::text::js_length(text) <= max ? text : lapilli::text::js_slice(text, 0, static_cast<long long>(max) - 1) + "…";
}

//受け付けの面。TS 版の説明は TS 版の実行手段なので、台帳へ積む操作はそう書く
Json accepted_embed(const std::string& name, const std::string& emoji, const std::string& user_id) {
	const auto* action = reactions::find_action(name);
	const bool ledger = !reactions::is_builtin_only(name);
	return Json{{"title", clip(emoji + " " + std::string(action ? action->label : name) + " を受け付けました", 256)}, {"color", 0x5865f2},
		{"description", action ? action->summary : ""},
		{"fields", Json::array({Json{{"name", "実行手段"}, {"value", ledger ? "連合のタスク台帳" : "Cc の API"}, {"inline", false}},
			Json{{"name", "実行者"}, {"value", "<@" + user_id + ">"}, {"inline", true}}})}};
}

Json result_embed(const reactions::Reply& reply) {
	const auto* action = reactions::find_action(reply.action);
	return Json{{"title", std::string(reply.ok ? "✅ " : "⚠️ ") + std::string(action ? action->label : reply.action)}, {"color", reply.ok ? 0x57f287 : 0xfee75c}, {"description", clip(reply.text, 4000)}};
}

} // namespace

ReactionRuntime::ReactionRuntime(ReactionRuntimeDeps deps)
	: deps_(std::move(deps)), store_(prepared(deps_.open_db()), {"chat_message_id"}), entries_(deps_.workspace_root), runner_(ports()) {
	if (deps_.catalog && deps_.catalog->current().at("scanned_at") == Json(0)) deps_.catalog->refresh();
}

reactions::Ports ReactionRuntime::ports() {
	reactions::Ports out;
	out.enabled = [this] {
		const auto stored = deps_.config->snapshot();
		const admin::AdminSettings settings(stored, *deps_.env);
		return settings.workflow("reaction").enabled && settings.reaction_workflow_enabled();
	};
	out.entries = [this] { return entries_.read(); };
	out.overrides = [this] { return reactions::emoji_overrides(deps_.config->snapshot()); };
	out.policies = [this] { return reactions::action_policies(deps_.config->snapshot()); };
	out.has_capability = deps_.allowed;
	out.skill = [this](const std::string& name) -> std::optional<reactions::Skill> {
		const auto found = deps_.catalog->find(name);
		if (!found) return std::nullopt;
		return reactions::Skill{found->at("path").get<std::string>(), dictionary::SkillCatalog::read_body(*found)};
	};
	out.project_of = [this](const std::string& name) -> std::optional<std::string> {
		const auto wanted = projects::normalize_repo_path(name);	//区切りと大小をそろえる
		for (const auto& row : deps_.projects->list()) {
			if (row.code == name || lapilli::text::ascii_lower(row.project) == wanted || projects::normalize_repo_path(row.repo_path) == wanted) return row.code;
		}
		return std::nullopt;
	};
	out.domain_review = [this](const std::string& project) {
		const auto row = deps_.projects->find_by_code(project);
		return !row || row->domain_review;
	};
	if (deps_.local_prs) {
		out.list_prs = [this](const std::optional<std::string>& project) -> reactions::PrList {
			pr::LocalPrListOptions options;
			if (project) {
				const auto row = deps_.projects->find_by_code(*project);
				if (!row || !row->repo_origin) return {false, "", "このスレッドのプロジェクトのリポジトリを特定できません"};
				options.repository = row->repo_origin;
			}
			const auto digest = pr::build_local_pr_digest(deps_.local_prs, options);
			return {!digest.error, digest.markdown, ""};
		};
	}
	out.submit = [this](const reactions::Order& order) {
		if (!deps_.ledger) throw std::runtime_error("the federation task ledger is not available");
		federation::SubmitTaskInput input;
		input.project = order.project;
		input.provider = "claude";
		input.untrusted_input = true;	//対象の投稿は持ち主が書いたとは限らない
		input.brief = order.prompt + "\n\n- 目安のモデル: " + order.model + "\n- 作業場所: " + order.cwd + "\n";
		return deps_.ledger->submit(input).task_id;
	};
	out.now_ms = shared::now_ms;
	out.log = deps_.log;
	return out;
}

http::ReactionRouteDeps ReactionRuntime::routes() {
	http::ReactionRouteDeps out;
	out.write_enabled = deps_.enabled;
	out.tables = deps_.config;
	out.env = deps_.env;
	out.entries = &entries_;
	out.catalog = deps_.catalog;
	out.authorized = [staff = deps_.staff] {
		const auto count = [staff](staff::Platform platform) { return staff ? staff->count_by_capability(platform, staff::StaffCapability::merge_pr) : 0; };
		return std::pair{count(staff::Platform::discord), count(staff::Platform::slack)};
	};
	out.log = deps_.log;
	return out;
}

ReactionRuntime::Place ReactionRuntime::place_of(const std::string& channel_id) {
	return store_.read([&](org::Tx& tx) {
		Place out;
		const auto project_of_path = [this](const std::string& path) -> std::optional<std::string> {
			const auto row = deps_.projects->find_by_repo_path(path);
			return row ? std::optional(row->code) : std::nullopt;
		};
		if (tx.has_table("desk_requests")) {
			if (const auto row = tx.first("SELECT project_code, routing_repo FROM desk_requests WHERE discord_thread_id = ? LIMIT 1", {channel_id})) {
				out.thread = true;
				out.project = org::text_of(*row, "project_code");
				if (const auto repo = org::text_of(*row, "routing_repo"); !out.project && repo) out.project = project_of_path(*repo);
				return out;
			}
		}
		if (!tx.has_table("discord_session_channels")) return out;
		//同じチャンネルの行が複数あれば、動いている物・新しい物を取る
		const auto row = tx.first("SELECT session_id, channel_kind FROM discord_session_channels WHERE channel_id = ? ORDER BY (status = 'active') DESC, ts DESC, rowid DESC LIMIT 1", {channel_id});
		if (!row || org::text_of(*row, "channel_kind") != "thread") return out;
		out.thread = out.session = true;
		const auto session = tx.has_table("sessions") ? tx.first("SELECT repo_path FROM sessions WHERE id = ?", {row->at("session_id")}) : std::nullopt;
		if (session) out.project = project_of_path(session->at("repo_path").get<std::string>());
		return out;
	});
}

void ReactionRuntime::record(bool added, const std::string& message_id, const std::string& user_id, const std::string& emoji) {
	store_.write([&](org::Tx& tx) {
		const auto row = tx.has_table("discord_message_map") ? tx.first("SELECT chat_message_id FROM discord_message_map WHERE discord_message_id = ?", {message_id}) : std::nullopt;
		if (!row) return false;
		const auto kind = reaction_kind(emoji);
		if (added) {
			tx.exec("INSERT INTO chat_message_reactions (message_id, discord_user_id, kind, ts) VALUES (?, ?, ?, ?) ON CONFLICT(message_id, discord_user_id, kind) DO NOTHING",
				{row->at("chat_message_id"), user_id, kind, shared::now_ms() / 1000});
		} else {
			tx.exec("DELETE FROM chat_message_reactions WHERE message_id = ? AND discord_user_id = ? AND kind = ?", {row->at("chat_message_id"), user_id, kind});
		}
		return true;
	});
}

void ReactionRuntime::reply(const std::string& channel_id, const std::string& message_id, Json embed) const {
	try {
		deps_.guild->send(channel_id, Json{{"embeds", Json::array({std::move(embed)})}, {"message_reference", Json{{"message_id", message_id}, {"fail_if_not_exists", false}}},
			{"allowed_mentions", Json{{"parse", Json::array()}, {"replied_user", false}}}});
	} catch (const std::exception& error) {
		deps_.log(std::string("reaction workflow: reply failed: ") + error.what());
	}
}

void ReactionRuntime::process(bool added, const Json& data) {
	const auto channel_id = text_at(data, "channel_id");
	const auto message_id = text_at(data, "message_id");
	const auto user_id = text_at(data, "user_id");
	const auto emoji = data.contains("emoji") && data.at("emoji").is_object() ? text_at(data.at("emoji"), "name") : std::string();
	if (channel_id.empty() || message_id.empty() || user_id.empty() || emoji.empty()) return;
	record(added, message_id, user_id, emoji);
	if (!added) return;
	const auto place = place_of(channel_id);
	if (!place.thread) return;
	if (!deps_.allowed(user_id, staff::StaffCapability::reaction_workflow)) {
		deps_.log("reaction workflow: ignored unauthorized user=" + user_id);
		return;
	}
	const auto message = deps_.guild->message(channel_id, message_id);
	reactions::Input input;
	input.dedupe_key = message_id;
	input.emoji = emoji;
	input.user_id = user_id;
	input.message = text_at(message, "content");
	input.author = message.contains("author") && message.at("author").is_object() ? text_at(message.at("author"), "username") : std::string();
	if (input.author.empty()) input.author = "unknown";
	input.project = place.project;
	input.session = place.session;
	runner_.handle(input, {[&](const std::string& action) { reply(channel_id, message_id, accepted_embed(action, emoji, user_id)); },
		[&](const reactions::Reply& result) { reply(channel_id, message_id, result_embed(result)); }});
}

void ReactionRuntime::on_dispatch(const notify::GatewayDispatch& dispatch) {
	const bool added = dispatch.type == "MESSAGE_REACTION_ADD";
	if (!listening() || (!added && dispatch.type != "MESSAGE_REACTION_REMOVE")) return;
	const auto& data = dispatch.data;
	if (text_at(data, "guild_id") != deps_.guild->id()) return;
	//Bot が付けた物 (自分の案内など) は見ない
	const auto pointer = Json::json_pointer("/member/user/bot");
	if (data.contains(pointer) && data.at(pointer) == Json(true)) return;
	const bool taken = lane_.post([this, added, data] {
		try {
			process(added, data);
		} catch (const std::exception& error) {
			deps_.log(std::string("reaction workflow: failed: ") + error.what());
		}
	});
	if (!taken) deps_.log("reaction workflow: dropped a reaction (busy)");
}

} // namespace concordia::app
