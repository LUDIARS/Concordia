// /v1/privacy の口 (P7k)。説明は privacy_routes.hpp。
#include "http/privacy_routes.hpp"

#include "http/staff_routes.hpp"
#include "retention/personal_data.hpp"

#include <lapilli/json.hpp>
#include <lapilli/url.hpp>

namespace concordia::http {

namespace {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

constexpr std::string_view kPrefix = "/v1/privacy/people/";

ServerResponse json(int status, const Json& body) { return ServerResponse::json(status, lapilli::json::stringify(body)); }
ServerResponse error(int status, const char* code) { return json(status, Json{{"error", code}}); }

bool known_platform(std::string_view platform) { return platform == "discord" || platform == "slack" || platform == "github" || platform == "cernere"; }

Json not_covered() {
	return Json::array({
		Json{{"store", "SQLite の WAL"}, {"max_days", 1},
			{"note", "消した行の旧いページが WAL に残る。 毎晩の掃除のあとに切り詰める (観測・GLab の窓口・クラウド実行の台帳も同じ)。"}},
		Json{{"store", "glab_unity_spec_drafts の下書き本文"}, {"max_days", 365},
			{"note", "下書きは PR の中身から作るので PR の作者の文章を含みうるが、 人と結び付けて引けない。 判定から期限で本文が消え、 行も期限で消える。"}},
		Json{{"store", "DB・zip・アーカイブの複製とバックアップ"}, {"max_days", nullptr},
			{"note", "Cc 自身はバックアップを取らない。 取る場合は元の保存期間より長く持たない運用とし、 削除はその複製の持ち主が行う。"}},
		Json{{"store", "拠点 (federation) 側の Cc"}, {"max_days", nullptr}, {"note", "拠点へ転送した発言は拠点の DB にある。 拠点の管理者に同じ削除を依頼する。"}},
		Json{{"store", "Discord / Slack 本体"}, {"max_days", nullptr}, {"note", "元の発言はプラットフォーム側にある。 本人が消すか、 プラットフォームへ依頼する。"}},
	});
}

Json incomplete_stores(std::string_view platform) {
	Json out = Json::array();
	if (platform == "cernere") return out;
	for (const auto& store : retention::ts_only_person_stores()) out.push_back(store);
	return out;
}

//名前の分は保管庫が無くても empty で載せる。失敗した保管庫は incomplete に足す
template <class Run>
void add_side_stores(const std::vector<PersonSideStore>& stores, const Json& empty, Json& out, Json& incomplete, Run run) {
	for (const auto& store : stores) {
		for (const auto& name : store.names) out[name] = empty;
		try {
			const Json rows = run(store);
			for (const auto& [name, value] : rows.items()) out[name] = value;
		} catch (const std::exception&) {
			for (const auto& name : store.names) incomplete.push_back(name);
		}
	}
}

//JS の string.length (UTF-16 の単位の数。4 バイトの文字は 2)
std::size_t utf16_units(std::string_view text) {
	std::size_t units = 0;
	for (const char c : text) {
		const auto byte = static_cast<unsigned char>(c);
		if ((byte & 0xC0) != 0x80) units += 1;
		if (byte >= 0xF0) units += 1;
	}
	return units;
}

//TS 版 EraseSchema (z.object({confirm: string 1..64})、余計な鍵は通す) と confirm の一致
bool confirm_matches(const std::string& body, const std::string& user_id) {
	const auto parsed = lapilli::json::try_parse(body);
	if (!parsed || !parsed->is_object()) return false;
	const auto confirm = parsed->find("confirm");
	if (confirm == parsed->end() || !confirm->is_string()) return false;
	const auto& text = confirm->get_ref<const std::string&>();
	const auto units = utf16_units(text);
	return units >= 1 && units <= 64 && text == user_id;
}

} // namespace

std::optional<ServerResponse> handle_privacy(const PrivacyRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const std::string_view path = request.path;
	if (path != "/v1/privacy" && path.rfind("/v1/privacy/", 0) != 0) return std::nullopt;
	if (!deps.enabled || deps.db == nullptr || deps.db_mutex == nullptr) return error(503, "privacy_disabled");
	if (auto rejected = admin_actor_rejection(context.admin_actor)) return rejected;
	if (path.rfind(kPrefix, 0) != 0) return error(404, "not_found");
	const auto rest = path.substr(kPrefix.size());
	const auto slash = rest.find('/');
	if (slash == std::string_view::npos || slash == 0 || slash + 1 == rest.size() || rest.find('/', slash + 1) != std::string_view::npos) {
		return error(404, "not_found");
	}
	if (request.method != "GET" && request.method != "DELETE") return error(404, "not_found");
	const auto decode = [](std::string_view raw) {
		const auto decoded = lapilli::url::decode_uri_component(raw);
		return decoded ? *decoded : std::string(raw);
	};
	const auto platform = decode(rest.substr(0, slash));
	const auto user_id = decode(rest.substr(slash + 1));
	if (!known_platform(platform)) return error(400, "invalid_platform");
	if (!retention::is_person_id(platform, user_id)) return error(400, "invalid_user_id");
	const auto now = deps.now_ms();
	if (request.method == "GET") {
		retention::PersonExport exported;
		{
			const std::lock_guard lock(*deps.db_mutex);
			exported = retention::export_person(*deps.db, platform, user_id, now);
		}
		Json stores = Json::object();
		if (platform == "discord" || platform == "slack") stores[retention::kPersonStoreStaffMembers] = exported.staff_members;
		if (exported.web_push) stores[retention::kPersonStoreWebPush] = *exported.web_push;
		auto incomplete = incomplete_stores(platform);
		if (platform == "discord") add_side_stores(deps.discord_stores, Json::array(), stores, incomplete, [&](const auto& store) { return store.export_rows(user_id); });
		if (deps.log) deps.log("personal data exported platform=" + platform);
		return json(200, Json{{"platform", platform}, {"platform_user_id", user_id}, {"exported_at", exported.exported_at}, {"stores", stores},
							 {"incomplete", incomplete}});
	}
	if (!confirm_matches(request.body, user_id)) {
		return json(400, Json{{"error", "confirm_mismatch"}, {"detail", "body.confirm must repeat the user id"}});
	}
	Json counts = Json::object();
	retention::PersonErased erased;
	{
		const std::lock_guard lock(*deps.db_mutex);
		erased = retention::erase_person(*deps.db, platform, user_id, now);
	}
	if (platform != "cernere") counts[retention::kPersonStoreStaffMembers] = erased.staff_members;
	if (erased.web_push) counts[retention::kPersonStoreWebPush] = *erased.web_push;
	auto incomplete = incomplete_stores(platform);
	if (platform == "discord") add_side_stores(deps.discord_stores, Json(0), counts, incomplete, [&](const auto& store) { return store.erase(user_id); });
	if (erased.staff_members > 0 && deps.staff_changed) deps.staff_changed(platform);
	if (deps.log) {
		deps.log("personal data erased platform=" + platform + " staff_members=" + std::to_string(erased.staff_members) +
			(erased.web_push ? " web_push_subscriptions=" + std::to_string(*erased.web_push) : ""));
	}
	return json(200, Json{{"ok", true}, {"counts", counts}, {"retained", Json::array()}, {"incomplete", incomplete},
						 {"not_covered", not_covered()}});
}

} // namespace concordia::http
