// Domain: chat-platforms
// 審査の掲示の Discord 側 (P7i)。説明は test_forum_discord.hpp。
#include "notify/test_forum_discord.hpp"

#include "notify/test_forum_controls.hpp"
#include "desk/policy.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <concepts>
#include <type_traits>
#include <stdexcept>

namespace concordia::notify {

namespace {

using lapilli::Json;

//Discord の Unknown Channel / Unknown Message
constexpr std::int64_t kUnknownChannel = 10003;

constexpr const char* kControlsRemoved = "この候補の操作面は現在利用できません。";

Json no_mentions() {
	Json allowed = Json::object();
	allowed["parse"] = Json::array();
	return allowed;
}

const std::string& checked_id(const std::string& id) {
	if (!is_snowflake(id)) throw std::runtime_error("invalid discord id: " + lapilli::text::js_slice(id, 0, 40));
	return id;
}

DiscordCallResult must(const DiscordCallResult& result, const std::string& what) {
	if (!result.ok) throw std::runtime_error(what + " failed: " + result.error);
	return result;
}

std::optional<std::string> string_at(const Json& body, const char* key) {
	if (!body.is_object()) return std::nullopt;
	const auto found = body.find(key);
	if (found == body.end() || !found->is_string()) return std::nullopt;
	return found->get<std::string>();
}

ForumChannelInfo channel_info(const Json& body) {
	ForumChannelInfo info;
	info.id = string_at(body, "id").value_or("");
	if (const auto type = body.find("type"); type != body.end() && type->is_number_integer()) info.type = type->get<int>();
	info.name = string_at(body, "name").value_or("");
	if (const auto meta = body.find("thread_metadata"); meta != body.end() && meta->is_object()) {
		const auto archived = meta->find("archived");
		info.archived = archived != meta->end() && archived->is_boolean() && archived->get<bool>();
	}
	if (const auto tags = body.find("applied_tags"); tags != body.end() && tags->is_array()) {
		for (const auto& tag : *tags) {
			if (tag.is_string()) info.applied_tags.push_back(tag.get<std::string>());
		}
	}
	if (const auto tags = body.find("available_tags"); tags != body.end() && tags->is_array()) {
		for (const auto& tag : *tags) {
			const auto id = string_at(tag, "id");
			const auto name = string_at(tag, "name");
			if (id && name) info.available_tags.push_back(ForumTag{*id, *name});
		}
	}
	return info;
}

//TS 版 resolveThread (消えていれば nullopt、スレッドでなければ投げる)
std::optional<ForumChannelInfo> resolve_thread(const ForumPort& port, const std::string& thread_id) {
	auto channel = port.fetch_channel(thread_id);
	if (!channel) return std::nullopt;
	if (channel->type != kChannelPublicThread && channel->type != kChannelPrivateThread) {
		throw std::runtime_error("Test surface is not a thread: " + thread_id);
	}
	return channel;
}

//TS 版 findTestForum (Forum でなければ nullopt)
std::optional<ForumChannelInfo> find_forum(const ForumPort& port, const std::string& forum_id) {
	if (forum_id.empty()) return std::nullopt;
	auto forum = port.fetch_channel(forum_id);
	if (!forum || forum->type != kChannelGuildForum) return std::nullopt;
	return forum;
}

//TS 版 appliedStatusTags (Forum が無い・タグが 1 つも無ければ nullopt)
std::optional<std::vector<std::string>> applied_status_tags(const std::optional<ForumChannelInfo>& forum, const TestForumCandidate& candidate,
	const std::vector<std::string>& current) {
	if (!forum || forum->available_tags.empty()) return std::nullopt;
	return reconcile_test_forum_tag_ids(forum->available_tags, current, candidate.check_status, candidate.detail && candidate.detail->mergeable);
}

//TS 版 writeKeepingArchiveState (閉じていたら開けて書き、書き終えたら (失敗しても) 閉じ直す)
void write_keeping_archive_state(const ForumPort& port, ForumChannelInfo& thread, const std::function<void()>& write) {
	const bool was_archived = thread.archived;
	if (was_archived) {
		port.set_archived(thread.id, false);
		thread.archived = false;
	}
	const auto reclose = [&port, &thread, was_archived] {
		if (was_archived && !thread.archived) {
			port.set_archived(thread.id, true);
			thread.archived = true;
		}
	};
	try {
		write();
	} catch (...) {
		reclose();
		throw;
	}
	reclose();
}

std::vector<std::string> sorted(std::vector<std::string> values) {
	std::sort(values.begin(), values.end(), lapilli::text::JsLess{});
	return values;
}

} // namespace

ForumPort rest_forum_port(const DiscordRest& rest) {
	ForumPort port;
	const DiscordRest* r = &rest;
	port.fetch_channel = [r](const std::string& id) -> std::optional<ForumChannelInfo> {
		const auto result = r->call("GET", "/channels/" + checked_id(id), std::nullopt);
		if (!result.ok) {
			if (result.code == kUnknownChannel) return std::nullopt;
			throw std::runtime_error("discord channel fetch failed: " + result.error);
		}
		auto info = channel_info(result.body.value_or(Json::object()));
		if (info.id.empty()) info.id = id;
		return info;
	};
	port.set_archived = [r](const std::string& id, bool archived) {
		must(r->call("PATCH", "/channels/" + checked_id(id), Json{{"archived", archived}}), "discord thread archive");
	};
	port.set_name = [r](const std::string& id, const std::string& name) {
		must(r->call("PATCH", "/channels/" + checked_id(id), Json{{"name", name}}), "discord thread rename");
	};
	port.set_applied_tags = [r](const std::string& id, const std::vector<std::string>& tags) {
		must(r->call("PATCH", "/channels/" + checked_id(id), Json{{"applied_tags", tags}}), "discord thread tags");
	};
	port.edit_starter = [r](const std::string& thread_id, const std::string& content) {
		//Forum の投稿の最初の投稿の ID はスレッドの ID と同じ
		const auto& id = checked_id(thread_id);
		const auto result = r->call("PATCH", "/channels/" + id + "/messages/" + id, Json{{"content", content}, {"allowed_mentions", no_mentions()}});
		if (!result.ok && result.code == kDiscordUnknownMessage) return false;
		must(result, "discord starter edit");
		return true;
	};
	port.send = [r](const std::string& thread_id, const std::string& content) {
		const auto result = must(r->call("POST", "/channels/" + checked_id(thread_id) + "/messages",
									 Json{{"content", content}, {"allowed_mentions", no_mentions()}}),
			"discord thread send");
		return string_at(result.body.value_or(Json::object()), "id").value_or("");
	};
	port.clear_components = [r](const std::string& thread_id, const std::string& message_id, const std::string& content) {
		must(r->call("PATCH", "/channels/" + checked_id(thread_id) + "/messages/" + checked_id(message_id),
				 Json{{"content", content}, {"components", Json::array()}}),
			"discord controls edit");
	};
	port.create_thread = [r](const std::string& forum_id, const std::string& name, const std::string& content,
							 const std::optional<std::vector<std::string>>& tags) {
		Json body = Json::object();
		body["name"] = name;
		body["message"] = Json{{"content", content}, {"allowed_mentions", no_mentions()}};
		if (tags) body["applied_tags"] = *tags;
		const auto result = must(r->call("POST", "/channels/" + checked_id(forum_id) + "/threads", body), "discord forum post");
		const auto id = string_at(result.body.value_or(Json::object()), "id");
		if (!id) throw std::runtime_error("discord forum post returned no thread id");
		return *id;
	};
	port.delete_channel = [r](const std::string& id) { must(r->call("DELETE", "/channels/" + checked_id(id), std::nullopt), "discord thread delete"); };
	port.send_with_components = [r](const std::string& thread_id, const std::string& content, const Json& components) {
		const auto result = must(r->call("POST", "/channels/" + checked_id(thread_id) + "/messages",
									 Json{{"content", content}, {"components", components}, {"allowed_mentions", no_mentions()}}),
			"discord thread send");
		const auto id = string_at(result.body.value_or(Json::object()), "id");
		if (!id) throw std::runtime_error("discord thread send returned no message id");
		return *id;
	};
	port.edit_message = [r](const std::string& thread_id, const std::string& message_id, const std::string& content, const Json& components) {
		must(r->call("PATCH", "/channels/" + checked_id(thread_id) + "/messages/" + checked_id(message_id),
				 Json{{"content", content}, {"components", components}, {"allowed_mentions", no_mentions()}}),
			"discord controls edit");
	};
	port.report_thread = [r](const std::string& thread_id) { return rest_report_thread_port(*r, thread_id); };
	return port;
}

namespace {

//TS 版 writeToSurfaceThread (消えたスレッドには書けないので投げる)
template <class F>
	requires std::invocable<F, const ForumChannelInfo&>
auto write_to_surface_thread(const ForumPort& port, const std::string& thread_id, F&& write) {
	auto thread = resolve_thread(port, thread_id);
	if (!thread) throw std::runtime_error("Test surface thread is unavailable: " + thread_id);
	using Result = std::invoke_result_t<F, const ForumChannelInfo&>;
	if constexpr (std::is_void_v<Result>) {
		write_keeping_archive_state(port, *thread, [&] { write(*thread); });
	} else {
		Result out{};
		write_keeping_archive_state(port, *thread, [&] { out = write(*thread); });
		return out;
	}
}

} // namespace

TestForumSurfaceUi test_forum_surface_ui(ForumPort port) {
	TestForumSurfaceUi ui;
	ui.refresh_controls = [port](const TestSurfaceRow& surface) {
		if (!surface.controls_message_id) throw std::runtime_error("Test surface controls message is missing: " + std::to_string(surface.id));
		write_to_surface_thread(port, surface.thread_id, [&](const ForumChannelInfo& thread) {
			const auto payload = render_test_forum_controls(surface);
			port.edit_message(thread.id, *surface.controls_message_id, payload.content, payload.components);
		});
	};
	ui.post_notice = [port](const TestSurfaceRow& surface, const std::string& content) {
		write_to_surface_thread(port, surface.thread_id, [&](const ForumChannelInfo& thread) { port.send(thread.id, desk::js_slice(content, 2000)); });
	};
	return ui;
}

TestForumAdapter test_forum_discord_adapter(ForumPort port, std::string forum_id, ReviewReportReceiptRepository* receipts, std::function<std::int64_t()> now_ms) {
	TestForumAdapter adapter;
	if (!now_ms) now_ms = shared::now_ms;
	adapter.post_review_report = [port, receipts, now_ms](const TestSurfaceRow& surface, const TestForumCandidate& candidate) {
		if (!receipts) throw std::runtime_error("Review report receipts ledger is not configured");
		write_to_surface_thread(port, surface.thread_id, [&](const ForumChannelInfo& thread) {
			post_review_documents(port.report_thread(thread.id), receipts->ledger(thread.id), review_documents(candidate), now_ms);
		});
	};
	adapter.render = [port](const TestSurfaceRow& surface) {
		return write_to_surface_thread(port, surface.thread_id, [&](const ForumChannelInfo& thread) {
			const auto payload = render_test_forum_controls(surface);
			return port.send_with_components(thread.id, payload.content, payload.components);
		});
	};
	adapter.refresh_controls = test_forum_surface_ui(port).refresh_controls;
	adapter.create = [port, forum_id](const TestForumCandidate& candidate) {
		const auto forum = find_forum(port, forum_id);
		if (!forum) throw std::runtime_error("Test forum is unavailable: " + (forum_id.empty() ? std::string("(empty id)") : forum_id));
		const auto tags = applied_status_tags(forum, candidate, {});
		//メンションの知らせ (提出セッションの操作者) は写さない
		return port.create_thread(forum_id, test_forum_thread_name(candidate), test_forum_starter_content(candidate), tags);
	};
	adapter.update = [port, forum_id](const TestSurfaceRow& surface, const TestForumCandidate& candidate) {
		auto thread = resolve_thread(port, surface.thread_id);
		if (!thread) return;
		write_keeping_archive_state(port, *thread, [&] {
			port.edit_starter(thread->id, test_forum_starter_content(candidate));
			const auto name = test_forum_thread_name(candidate);
			if (thread->name != name) {
				port.set_name(thread->id, name);
				thread->name = name;
			}
			const auto current = thread->applied_tags;
			const auto tags = applied_status_tags(find_forum(port, forum_id), candidate, current);
			if (tags && sorted(current) != sorted(*tags)) {
				port.set_applied_tags(thread->id, *tags);
				thread->applied_tags = *tags;
			}
		});
	};
	adapter.clear_controls = [port](const TestSurfaceRow& surface) {
		if (!surface.controls_message_id) return;
		auto thread = resolve_thread(port, surface.thread_id);
		if (!thread) throw std::runtime_error("Test surface thread is unavailable: " + surface.thread_id);
		write_keeping_archive_state(port, *thread, [&] { port.clear_components(thread->id, *surface.controls_message_id, kControlsRemoved); });
	};
	adapter.post_status_change = [port](const TestSurfaceRow& surface, const TestForumCandidate& candidate) {
		auto thread = resolve_thread(port, surface.thread_id);
		if (!thread) return;
		//知らせに添えるマージのボタンは、送る直前の受付の状態で出し分ける
		write_keeping_archive_state(port, *thread, [&] {
			port.send_with_components(thread->id, test_forum_status_change_message(candidate), status_change_components(candidate, surface.id, surface.run_state));
		});
	};
	adapter.post_merged = [port](const TestSurfaceRow& surface, const TestForumTerminal& terminal) {
		auto thread = resolve_thread(port, surface.thread_id);
		if (!thread) return;
		if (thread->archived) port.set_archived(thread->id, false);
		port.send(thread->id, test_forum_merged_message(terminal.pr_number));
	};
	adapter.close = [port](const TestSurfaceRow& surface, const std::string&) {
		auto thread = resolve_thread(port, surface.thread_id);
		if (!thread) return;
		if (!thread->archived) port.set_archived(thread->id, true);
	};
	return adapter;
}

TestForumPurgeResult purge_closed_test_threads(const ForumPort& port, TestSurfaceRepository& surfaces,
	const std::function<void(const std::string&)>& info, const std::function<void(const std::string&)>& warn) {
	TestForumPurgeResult result;
	for (const auto& surface : surfaces.list_closed()) {
		try {
			const auto thread = port.fetch_channel(surface.thread_id);
			if (!thread) {
				result.missing += 1;
				continue;
			}
			port.delete_channel(surface.thread_id);
			result.deleted += 1;
		} catch (const std::exception& error) {
			result.failed += 1;
			if (warn) warn("test forum purge failed surface=" + std::to_string(surface.id) + ": " + error.what());
		}
	}
	if (info) {
		info("test forum closed threads purged deleted=" + std::to_string(result.deleted) + " missing=" + std::to_string(result.missing) +
			" failed=" + std::to_string(result.failed));
	}
	return result;
}

} // namespace concordia::notify
