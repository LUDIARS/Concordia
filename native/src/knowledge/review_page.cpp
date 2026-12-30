// Domain: knowledge-flow
#include "knowledge/review_page.hpp"

#include "knowledge_search/answer.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <map>

namespace concordia::knowledge {

namespace {

using knowledge_search::escape_html;

constexpr const char* kStyle =
	"body{margin:0;background:#f5f4ef;color:#202725;font:16px/1.6 system-ui,sans-serif}main{max-width:76ch;padding:24px;margin:auto}article{background:white;border:1px solid #d8ddd8;padding:20px;margin:16px 0;border-radius:8px}"
	"pre{white-space:pre-wrap;overflow-wrap:anywhere;font:inherit}p{overflow-wrap:anywhere}form{display:inline-block;margin:4px}button,a{padding:6px 12px}button{font:inherit;cursor:pointer}a{color:#175b50}";

//操作を管理トークン付きで送る。トークンは Web の画面 (web/src/lib/admin-token.ts) と同じ所に、タブの間だけ覚える
constexpr const char* kScript = R"JS(
const key = "concordia-admin-token";
document.addEventListener("submit", async (event) => {
	event.preventDefault();
	const button = event.target.querySelector("button");
	button.disabled = true;
	const send = () => fetch(event.target.action, { method: "POST", headers: { "x-concordia-admin-token": sessionStorage.getItem(key) || "" } });
	try {
		let answer = await send();
		if (answer.status === 401 || answer.status === 403) {
			const token = (window.prompt("管理トークンを入力してください (Cc の CONCORDIA_ADMIN_TOKEN に設定した値)") || "").trim();
			if (token) {
				sessionStorage.setItem(key, token);
				answer = await send();
				if (answer.status === 401 || answer.status === 403) sessionStorage.removeItem(key);
			}
		}
		if (answer.ok) return location.reload();
		const body = await answer.json().catch(() => ({}));
		alert(body.error || "HTTP " + answer.status);
	} catch {
		alert("Cc に届きませんでした。");
	}
	button.disabled = false;
});
)JS";

std::string text_at(const Json& row, const char* key) { return org::text_of(row, key).value_or(""); }

std::string button(const std::string& path, const char* label) { return "<form method=\"post\" action=\"" + path + "\"><button>" + label + "</button></form>"; }

} // namespace

Json review_list(org::Store& store) {
	return store.read([](org::Tx& tx) {
		Json articles = Json::array();
		for (const auto& row : tx.query("SELECT a.id,a.url,a.state,j.report,j.page,j.error,j.attempts,d.action FROM knowledge_flow_articles a LEFT JOIN knowledge_flow_jobs j ON j.article_id=a.id "
										"LEFT JOIN knowledge_flow_decisions d ON d.article_id=a.id ORDER BY a.id DESC")) {
			const auto id = row.at("id").get<std::int64_t>();
			const auto state = text_at(row, "state");
			const auto attempts = row.at("attempts").is_null() ? 0 : row.at("attempts").get<std::int64_t>();
			const auto report = lapilli::json::try_parse(text_at(row, "report"));
			const auto page = lapilli::json::try_parse(text_at(row, "page"));
			const auto action = text_at(row, "action");
			const bool held = is_held(state, attempts);
			const bool adopted = action == "adopt" || action == "skill";
			const auto* evaluation = report ? &report->at("evaluation") : nullptr;
			const bool technical = evaluation && evaluation->at("technical") == Json(true);
			const auto title = page ? text_at(*page, "title") : text_at(row, "url");
			Json actions = Json::array();
			if (state == "review") {
				if (evaluation && evaluation->at("verdict") == Json("採用候補")) {
					actions.push_back("adopt");
					if (technical) actions.push_back("skill");
				}
				actions.push_back("skip");
			}
			if (state == "review" || held) actions.push_back("retry");
			Json documents = Json::array();
			if (adopted) documents.push_back("knowledge");
			if (adopted && technical) documents.push_back("procedure");
			if (action == "skill") documents.push_back("skill");
			articles.push_back(Json{{"id", id}, {"url", row.at("url")}, {"title", title}, {"state", state}, {"held", held}, {"attempts", attempts}, {"error", row.at("error")}, {"decision", row.at("action")},
				{"category", evaluation ? evaluation->at("category") : Json(nullptr)}, {"verdict", evaluation ? evaluation->at("verdict") : Json(nullptr)},
				{"report", report ? Json(render_report(id, title, *report)) : Json(nullptr)}, {"actions", std::move(actions)}, {"documents", std::move(documents)}});
		}
		Json deliveries = Json::array();
		for (auto& row : tx.query("SELECT rowid AS seq,state FROM knowledge_flow_notifications WHERE state IN ('unknown','failed','sending')")) deliveries.push_back(std::move(row));
		return Json{{"articles", std::move(articles)}, {"deliveries", std::move(deliveries)}};
	});
}

std::string review_html(const Json& list, const std::string& notice) {
	static const std::map<std::string, const char*> kActions = {{"adopt", "採用"}, {"skill", "AIスキルも採用"}, {"skip", "見送り"}, {"retry", "再分析"}};
	static const std::map<std::string, const char*> kDocuments = {{"knowledge", "ナレッジ"}, {"procedure", "手順書"}, {"skill", "AIスキル"}};
	struct Count {
		std::string category;
		int total = 0;
		int adopted = 0;
	};
	std::vector<Count> counts;
	std::string articles;
	for (const auto& row : list.at("articles")) {
		const auto id = std::to_string(row.at("id").get<std::int64_t>());
		const auto path = "/v1/knowledge-flow/articles/" + id + "/";
		if (const auto category = org::text_of(row, "category")) {
			auto found = std::find_if(counts.begin(), counts.end(), [&](const Count& c) { return c.category == *category; });
			if (found == counts.end()) found = counts.insert(counts.end(), {*category});
			++found->total;
			if (!row.at("documents").empty()) ++found->adopted;
		}
		std::string controls;
		for (const auto& action : row.at("actions")) controls += button(path + action.get<std::string>(), kActions.at(action.get<std::string>()));
		for (const auto& kind : row.at("documents")) {
			const auto name = kind.get<std::string>();
			controls += "<a href=\"" + path + name + ".md\">" + kDocuments.at(name) + "を保存</a>";
		}
		articles += "<article><h2>#" + id + " " + escape_html(text_at(row, "title")) + "</h2><p>" + escape_html(text_at(row, "url")) + " · " + (row.at("held") == Json(true) ? "保留" : escape_html(text_at(row, "state"))) + " " +
			escape_html(text_at(row, "error")) + "</p><pre>" + escape_html(text_at(row, "report")) + "</pre>" + controls + "</article>";
	}
	std::string summary;
	for (const auto& c : counts) summary += (summary.empty() ? "" : " / ") + escape_html(c.category) + ": " + std::to_string(c.total) + "件（採用 " + std::to_string(c.adopted) + "件）";
	std::string deliveries;
	for (const auto& row : list.at("deliveries")) {
		const auto seq = std::to_string(row.at("seq").get<std::int64_t>());
		deliveries += "<p>通知 #" + seq + " · " + escape_html(text_at(row, "state")) + "</p>";
		if (text_at(row, "state") == "failed") deliveries += button("/v1/knowledge-flow/deliveries/" + seq + "/retry", "再送");
	}
	return "<!doctype html><html lang=\"ja\"><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>記事レビュー</title><style>" + std::string(kStyle) +
		   "</style><main><h1>記事レビュー</h1>" + (notice.empty() ? "" : "<p role=\"alert\">" + escape_html(notice) + "</p>") + summary + deliveries +
		   (articles.empty() ? "<p>受付済みの記事はありません。</p>" : articles) + "</main><script>" + kScript + "</script></html>";
}

const std::string& review_policy() {
	static const std::string policy = "default-src 'none'; style-src 'unsafe-inline'; script-src 'sha256-" + lapilli::crypto::base64_encode(lapilli::crypto::sha256_raw(kScript)) +
		"'; connect-src 'self'; form-action 'self'; base-uri 'none'; frame-ancestors 'none'";
	return policy;
}

} // namespace concordia::knowledge
