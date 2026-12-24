// Domain: parttimer-review-scheduling
#include "cron/jobs.hpp"

#include "cron/schedule.hpp"
#include "shared/iso_time.hpp"
#include "shared/number_text.hpp"
#include "taskflow/collation.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>

namespace concordia::cron {

namespace {

constexpr std::int64_t kDay = 86'400'000;
constexpr std::size_t kMaxProposals = 20;
constexpr std::size_t kFilesPerRepo = 30;

#define CRON_COMMON_RULES R"(
### 返し方

- 材料は params.data だけです。 Cc・Memoria・Actio のローカル API やファイルには届かない前提で判断してください。
- data.truncated があれば、 その件数分の材料が上限のため省かれています。 省かれた分は推測しないでください。
- result の summary (400 文字以内) に結論を、 detail.items に項目ごとの所見 (文字列の配列) を入れて返してください。

### やらないこと

書き込み・通知・PR 作成・Issue 作成・外部への投稿。 反映は Cc が result を読んで行います。)"
#define CRON_PROPOSAL_FORMAT R"(提案の個別承認は不要です (neco の指示)。cloud_fix の提案は Cc が Codex Cloud へ自動で割り当て、Revisor の審査を通ったものだけがマージされます。審査が安全側の関門なので、承認待ちを理由に提案を控えないでください。
dots は detail.proposals に提案を最大 20 件、優先順で返してください。detail.items の報告用の文字列も残してください。
各提案の形式は {title, reason, target_repo, kind, instruction?} です。title は120文字、根拠を含む reason は500文字までです。
実装できる修正は kind=cloud_fix とし、instruction に具体的な実装指示を3000文字以内で入れてください。
人間の判断が要るものは kind=human_judgment とし、判断点を reason に入れてください。
)"

constexpr std::string_view kStatusBody = R"(LUDIARS 公開サービスの稼働状況の日報の要約を作る回です。

params.data.services (code・名前・状態・本社の観測か) と前回の要約 (previous_summary) を見比べ、
止まっているサービス・状態の変わったサービス・確認できなかったサービスを先に挙げてください。
状態が unknown のものは「取得できず」と書き、 稼働しているとみなさないでください。
)" CRON_COMMON_RULES;
constexpr std::string_view kReviewBody = R"(LUDIARS Tier 1 リポの週次レビューで、 どこを重点的に見るべきかを提案する回です。

params.data.repos は、 リポごとの前回レビューの HEAD から今回の HEAD までの差分の統計とファイル一覧です
(コード本文は含みません)。 変更の大きいファイル・設計の境界 (API・DB・認証・設定) に触れていそうな変更を挙げ、
リポごとに「見るべきファイルと理由」を detail.items に返してください。 status が unknown のリポは ref が取れていません。
)" CRON_COMMON_RULES;
constexpr std::string_view kArticleBody = R"(「AIノート」記事の隔週レビューで、 現行化の下書きを作る回です。

params.data.articles は今回の対象 (流行やツール更新の影響を受けうる記事のうち、 最終レビューが 14 日以上前のもの) です。
記事ごとに、 古くなっていそうな事実主張 (ポート・API・コマンド・料金・仕様・数値) と、 内容・文体・構成を変えない最小の直し方の案を
detail.items に返してください。 本文が読めない記事は「本文を確認できず」とし、 推測で直し案を作らないでください。
)" CRON_COMMON_RULES;
constexpr std::string_view kDependencyBody = R"(LUDIARS の公開リポの依存関係を点検し、報告と修正提案を返してください。実装は Cc が Codex Cloud に割り当てます。

params.data.repos の各リポの declarations (main の package.json の依存の名前と版指定) を見て、 既知の脆弱性・大きく遅れた版・非互換の恐れがある更新候補と、既存挙動への影響の見立てを挙げてください。
manifests は所在の参考です (URL を読みに行く必要はありません)。 declarations の無いマニフェスト (Cargo.toml など) は所在だけの報告で構いません。
data は上限のため日替わりで一部のリポだけが入ります (truncated は今回入らなかった件数)。
前回の要約 (previous_summary) から変わった点を先に書き、
件数の合計より「どのパッケージが問題か」が分かる形を優先してください。
)" CRON_PROPOSAL_FORMAT R"(target_repo は params.data.repos の code を使用してください。code がない対象は detail.items に記してください。
パッケージ名・現在版→目標版、脆弱性や非互換の根拠、lockfile の更新と検証の指示を含めてください。
kind=cloud_fix はリポ内の依存更新と最小限の互換修正・回帰テストに限定します。major 更新は既存挙動を維持できる根拠と回帰テストの手順を示せる場合だけ提案してください。
安全に更新できる根拠がない候補は detail.items へ記載してください。更新案がない日も点検結果を返してください。
)" CRON_COMMON_RULES;
constexpr std::string_view kMailBody = R"(本社 Cc による Quaestor メール取り込みの結果を報告してください。
実行枠・日付、取り込み状態と分類別件数、確定・要確認・通知件数をまとめてください。
要確認 ID は一覧取得時点の既存分を含みます。失敗・結果不明・無効化・取得できなかった ID はその旨を示してください。
エラーはメッセージ ID と種別だけにし、rate_limit / auth は次回に回す旨を示してください。
sweep_status が crawler のときは、取り込みは Quaestor の常駐巡回が行っています (手動の取り込みは断られます)。crawler の ready・pending・processed・failures・last_failure・backfill を報告してください。
last_failure.category が認証系 (auth を含むもの) で failures が増えているなら、人間の再認証が要る点として summary の先頭に書いてください。
)" CRON_COMMON_RULES;
constexpr std::string_view kKaizenBody = R"(前日 JST の失敗・停滞の集計を読み、根拠の件数と改善の提案を返してください。
根拠が足りない場合は不足を示してください。実装、委託、タスク作成は行わないでください。
)" CRON_PROPOSAL_FORMAT R"(target_repo は材料にある project_codes のプロジェクトコードを指定してください。根拠から対象を決められなければ detail.items に不足を記してください。
kind=cloud_fix は既存リポ内で完結する保守・修正に限り、方針や権限の判断は kind=human_judgment としてください。
)" CRON_COMMON_RULES;

Json text_or_null(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

Json status_data(const std::string& date, const Sources& sources) {
	const auto snapshot = sources.services();
	auto rows = snapshot.services;
	const auto order = [](service_status::Health health) {
		switch (health) {
		case service_status::Health::down: return 0;
		case service_status::Health::unknown: return 1;
		case service_status::Health::up: return 2;
		case service_status::Health::unmonitored: return 3;
		}
		return 3;
	};
	std::stable_sort(rows.begin(), rows.end(), [&](const auto& a, const auto& b) {
		return order(a.state) != order(b.state) ? order(a.state) < order(b.state) : taskflow::locale_compare(a.code, b.code) < 0;
	});
	Json services = Json::array();
	for (const auto& row : rows) {
		const bool self = std::any_of(snapshot.sites.begin(), snapshot.sites.end(), [&](const auto& site) { return site.self && site.id == row.site_id; });
		services.push_back(Json{{"code", row.code}, {"name", row.name}, {"project", text_or_null(row.project)}, {"state", service_status::health_name(row.state)}, {"self", self}});
	}
	return Json{{"date", date}, {"previous_summary", text_or_null(sources.last_summary("ludiars-status-daily"))}, {"services", services}};
}

Json review_data(const std::string& date, const Sources& sources) {
	struct Row {
		Json target;
		int order = 1;
		const char* status = "unknown";
	};
	std::vector<Row> rows;
	for (auto& target : sources.review_targets()) {
		Row row{std::move(target)};
		if (row.target.at("head").is_string() && row.target.at("previousHead").is_string()) {
			const bool same = row.target.at("head") == row.target.at("previousHead");
			row.order = same ? 2 : 0;
			row.status = same ? "unchanged" : "changed";
		}
		rows.push_back(std::move(row));
	}
	std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.order != b.order ? a.order < b.order : a.target.at("files").size() > b.target.at("files").size(); });
	Json repos = Json::array();
	for (const auto& [target, order, status] : rows) {
		auto files = target.at("files").get<std::vector<Json>>();
		const auto total = files.size();
		const auto lines = [](const Json& file) {
			const auto count = [&](const char* key) { return file.at(key).is_number() ? file.at(key).get<std::int64_t>() : 0; };
			return count("added") + count("deleted");
		};
		std::stable_sort(files.begin(), files.end(), [&](const Json& a, const Json& b) { return lines(a) > lines(b); });
		if (files.size() > kFilesPerRepo) files.resize(kFilesPerRepo);
		repos.push_back(Json{{"repo", target.at("repo")}, {"code", target.at("code")}, {"status", status}, {"head", target.at("head")}, {"previous_head", target.at("previousHead")},
			{"reviewed_at", target.at("reviewedAt")}, {"commits", target.at("commits")}, {"files_total", total}, {"files", files}});
	}
	return Json{{"date", date}, {"repos", repos}};
}

Json article_data(const std::string& date, std::int64_t fired_at, const Sources& sources) {
	Json rows = Json::array();
	for (const auto& article : select_articles(sources.articles(), fired_at)) {
		rows.push_back(Json{{"title", article.at("title")}, {"section", article.at("section")}, {"last_reviewed", article.at("lastReviewed")}, {"note", article.at("note")}, {"url", article.at("url")}});
	}
	return Json{{"date", date}, {"previous_summary", text_or_null(sources.last_summary("ai-note-biweekly-review"))}, {"articles", rows}};
}

Json dependency_data(std::int64_t fired_at, const Sources& sources) {
	auto repos = sources.dependency_repos();
	std::erase_if(repos, [](const Json& repo) { return repo.at("manifests").empty(); });
	//日ごとに先頭を 1 つずらす。上限で落ちるのは末尾なので、日を追って全部を一巡する
	if (!repos.empty()) std::rotate(repos.begin(), repos.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(fired_at / kDay) % repos.size()), repos.end());
	return Json{{"previous_summary", text_or_null(sources.last_summary("deps-sweep-daily"))}, {"repos", repos}};
}

Json mail_data(std::int64_t fired_at, const Json& sweep) {
	const int hour = shared::require_integer<int>(jst_minute(fired_at).substr(11, 2));
	Json out{{"slot", hour < 12 ? "morning" : hour < 18 ? "noon" : "evening"}, {"date", jst_date(fired_at)}};
	for (const auto& [key, value] : sweep.items()) out[key] = value;
	return out;
}

Json kaizen_data(std::int64_t fired_at, const Sources& sources) {
	const auto day = previous_day(fired_at);
	Json out{{"date", day.date}};
	const auto facts = sources.kaizen_facts(day);
	for (const auto& [key, value] : facts.items()) out[key] = value;
	auto codes = sources.project_codes();
	std::sort(codes.begin(), codes.end(), lapilli::text::JsLess{});
	out["project_codes"] = codes;
	return out;
}

std::optional<std::string> text_at(const Json& row, const char* key) {
	return row.contains(key) && row.at(key).is_string() ? std::optional(row.at(key).get<std::string>()) : std::nullopt;
}
std::optional<std::string> bounded(const Json& row, const char* key, std::size_t limit) {
	if (!row.contains(key) || !row.at(key).is_string()) return std::nullopt;
	const auto text = row.at(key).get<std::string>();
	const auto trimmed = lapilli::text::js_trim(text);
	if (trimmed.empty() || lapilli::text::js_length(text) > limit) return std::nullopt;
	return scrub_text(trimmed);
}

std::string card_summary(const std::string& head, const std::string& title, const std::string& reason) {
	std::vector<std::string> parts{head, neutralize_line(title, 100), neutralize_line(reason, 175)};
	std::erase(parts, "");
	return lapilli::text::js_join(parts, " ／ ");
}

} // namespace

const std::vector<Job>& jobs() {
	static const std::vector<Job> kJobs = {
		{"ludiars-status-daily", "0 3 * * *", "要約", "LUDIARS ダッシュボード日報 (毎日)", kStatusBody, true, true, false},
		{"ludiars-review-weekly", "40 4 * * 1", "提案", "週次レビュー", kReviewBody, true, true, false},
		{"ai-note-biweekly-review", "10 6 1,15 * *", "下書き", "AIノート記事 隔週レビュー", kArticleBody, true, true, false},
		{"deps-sweep-daily", "10 7 * * *", "提案", "日次依存関係点検", kDependencyBody, true, false, true},
		{"quaestor-mail-sweep", "40 9,12,18 * * *", "報告", "メール監視", kMailBody, false, true, false},
		{"kaizen-daily", "0 9 * * *", "提案", "カイゼン (毎朝)", kKaizenBody, false, true, true},
	};
	return kJobs;
}
const Job* find_job(std::string_view name) {
	const auto it = std::find_if(jobs().begin(), jobs().end(), [name](const Job& job) { return job.name == name; });
	return it == jobs().end() ? nullptr : &*it;
}
const std::vector<std::string>& known_job_names() {
	static const std::vector<std::string> kNames = {"ludiars-status-daily", "ludiars-review-weekly", "vulnerability-response-daily", "ai-note-biweekly-review", "genius-ingest-daily", "deps-sweep-daily",
		"steam-persona-daily", "vultus-catalog-refresh-daily", "quaestor-invoice-monthly", "quaestor-mail-sweep", "quaestor-mail-watch-renew", "kaizen-daily"};
	return kNames;
}

KaizenDay previous_day(std::int64_t fired_at) {
	const auto end = *shared::parse_iso_ms(jst_date(fired_at) + "T00:00:00+09:00");
	return {jst_date(end - kDay), end - kDay, end};
}

std::vector<Json> select_articles(std::vector<Json> articles, std::int64_t now) {
	std::erase_if(articles, [&](const Json& article) {
		if (article.at("universality") == Json("evergreen")) return true;
		if (!article.at("lastReviewed").is_string()) return false;
		const auto at = shared::parse_iso_ms(article.at("lastReviewed").get<std::string>() + "T00:00:00+09:00");
		return at && *at > now - 14 * kDay;
	});
	const auto reviewed = [](const Json& article) { return article.at("lastReviewed").is_string() ? article.at("lastReviewed").get<std::string>() : std::string(); };
	std::stable_sort(articles.begin(), articles.end(), [&](const Json& a, const Json& b) { return reviewed(a) < reviewed(b); });
	return articles;
}

std::optional<Json> build_params(const Job& job, std::int64_t fired_at, const Sources& sources) {
	const auto key = dedupe_key(job.name, "", fired_at);
	const auto date = jst_date(fired_at);
	Json data;
	if (job.name == "ludiars-status-daily") data = status_data(date, sources);
	else if (job.name == "ludiars-review-weekly") data = review_data(date, sources);
	else if (job.name == "ai-note-biweekly-review") data = article_data(date, fired_at, sources);
	else if (job.name == "deps-sweep-daily") data = dependency_data(fired_at, sources);
	else if (job.name == "kaizen-daily") data = kaizen_data(fired_at, sources);
	else if (job.name == "quaestor-mail-sweep") {
		const auto sweep = sources.mail_sweep(key);
		if (!sweep) return std::nullopt;
		data = mail_data(fired_at, *sweep);
	} else throw std::invalid_argument("unknown cron job");
	Json envelope{{"job", job.name}, {"fired_at", shared::format_iso_ms(fired_at)}, {"dedupe_key", key}};
	if (job.envelope_args) {
		envelope["call_name"] = job.name;
		envelope["args"] = job.dated ? Json{{"date", date}} : Json::object();
	}
	return fit_params(scrub(envelope), scrub(data));
}

ProposalPlan plan_proposals(const Job& job, const Json& row, const std::vector<std::string>& codes) {
	const bool dependency = job.name == "deps-sweep-daily";
	const auto id = row.at("id").get<std::string>();
	const auto parse = [&](const char* key) { return row.at(key).is_string() ? lapilli::json::try_parse(row.at(key).get<std::string>()).value_or(Json(nullptr)) : Json(nullptr); };
	std::set<std::string> allowed(codes.begin(), codes.end());
	if (dependency) {
		std::set<std::string> inspected;
		const auto params = parse("params");
		const auto pointer = Json::json_pointer("/data/repos");
		if (params.is_object() && params.contains(pointer) && params.at(pointer).is_array()) {
			for (const auto& repo : params.at(pointer)) {
				if (repo.is_object() && repo.contains("code") && repo.at("code").is_string()) inspected.insert(repo.at("code").get<std::string>());
			}
		}
		std::erase_if(allowed, [&](const std::string& code) { return !inspected.contains(code); });
	}
	ProposalPlan out;
	const auto detail = parse("result_detail");
	if (!detail.is_object() || !detail.contains("proposals")) return out;
	const auto& items = detail.at("proposals");
	if (!items.is_array()) {
		out.rejected = 1;
		return out;
	}
	if (items.size() > kMaxProposals) out.rejected = items.size() - kMaxProposals;
	const auto run = lapilli::crypto::sha256_hex(id);
	std::set<std::pair<std::string, std::string>> seen;
	for (std::size_t index = 0; index < std::min(items.size(), kMaxProposals); ++index) {
		const auto& item = items[index];
		const auto title = item.is_object() ? bounded(item, "title", 120) : std::nullopt;
		const auto reason = item.is_object() ? bounded(item, "reason", 500) : std::nullopt;
		const auto project = item.is_object() ? text_at(item, "target_repo") : std::nullopt;
		const auto kind = item.is_object() ? text_at(item, "kind") : std::nullopt;
		const auto instruction = item.is_object() ? bounded(item, "instruction", 3000) : std::nullopt;
		if (!title || !reason || !project || !allowed.contains(*project) || !(kind == "human_judgment" || (kind == "cloud_fix" && instruction))) {
			++out.rejected;
			continue;
		}
		const auto key = "kaizen-" + run + "-" + std::to_string(index + 1);
		if (kind == "human_judgment") {
			out.judgments.push_back({index, key, *project, card_summary("人間の判断が必要", *title, *reason)});
			continue;
		}
		if (dependency && !seen.emplace(*project, *instruction).second) continue;
		out.fixes.push_back({index, key, *project, *title, *instruction, *reason});
	}
	return out;
}

std::string apply_proposals(const Job& job, const Json& row, const std::vector<std::string>& codes, const ProposalPorts& ports) {
	const auto plan = plan_proposals(job, row, codes);
	std::vector<std::string> lines;
	std::size_t proposed = 0;
	std::size_t cards = 0;
	std::size_t failed = 0;
	for (const auto& fix : plan.fixes) {
		const auto number = std::to_string(fix.index + 1);
		try {
			ports.propose(fix);
			++proposed;
			lines.push_back("- 提案 #" + number + " " + neutralize_line(fix.title, 65));
		} catch (const std::exception&) {
			++failed;
			ports.card(fix.key, fix.project, card_summary("提案を登録できません", fix.title, fix.reason));
			++cards;
			lines.push_back("- カード #" + number + " 提案を登録できません");
		}
	}
	for (const auto& judgment : plan.judgments) {
		ports.card(judgment.key, judgment.project, judgment.summary);
		++cards;
		lines.push_back("- カード #" + std::to_string(judgment.index + 1) + " 人間の判断が必要");
	}
	const auto id = row.at("id").get<std::string>();
	auto out = std::string(job.name == "deps-sweep-daily" ? "日次依存関係点検" : "日次カイゼン") + " " + id + " — 実装提案 " + std::to_string(proposed) + " 件・判断カード " + std::to_string(cards) +
		" 件・登録失敗 " + std::to_string(failed) + " 件・不正または件数超過 " + std::to_string(plan.rejected) + " 件";
	for (std::size_t i = 0; i < std::min<std::size_t>(lines.size(), 8); ++i) out += "\n" + lines[i];
	ResultView view{row.at("title").get<std::string>(), row.at("agent").get<std::string>(), "done", row.at("result_summary").is_string() ? row.at("result_summary").get<std::string>() : "",
		row.at("result_detail").is_string() ? lapilli::json::try_parse(row.at("result_detail").get<std::string>()).value_or(Json(nullptr)) : Json(nullptr), id, true};
	return clip(out + "\n" + result_post("提案", view), 1900, "");
}

} // namespace concordia::cron
