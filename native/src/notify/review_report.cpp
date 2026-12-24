// Domain: chat-platforms
// 審査レポートの文書と配送 (P7j)。説明は review_report.hpp。
#include "notify/review_report.hpp"

#include "desk/policy.hpp"
#include "notify/review_report_render.hpp"
#include "notify/review_report_text.hpp"
#include "shared/redact.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/json.hpp>

#include <algorithm>
#include <map>

namespace concordia::notify {

namespace {

using lapilli::Json;

constexpr const char* kDocumentKeyVersion = "review-document/v2";
constexpr std::size_t kInlineLimit = 1500;
constexpr std::size_t kPreviewLimit = 1200;
constexpr const char* kNoHistoryText =
	"この Revisor は詳細な実行履歴を返していません。以下は取得できた現在の結果です。開始時刻や未取得の結果を推測して補いません。";

std::string sha256(std::string_view text) { return lapilli::crypto::sha256_hex(text); }

std::string identity_of(const TestForumCandidate& candidate) { return candidate.repo_origin + "#" + js_number(candidate.pr_number); }

std::string attempt_of(const TestForumCandidate& candidate) {
	if (candidate.detail && candidate.detail->review_report) return candidate.detail->review_report->attempt_id;
	return candidate.head_sha;
}

Json optional_text(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

std::string join_non_empty(const std::vector<std::string>& parts, std::string_view separator) {
	std::vector<std::string> kept;
	for (const auto& part : parts) {
		if (!part.empty()) kept.push_back(part);
	}
	return join_lines(kept, separator);
}

//TS 版 fileSlug (小文字にするのは ASCII だけ)
std::string file_slug(const std::string& id) {
	std::string out;
	bool pending_dash = false;
	for (char c : id) {
		if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
		if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
			if (pending_dash && !out.empty()) out.push_back('-');
			pending_dash = false;
			out.push_back(c);
		} else {
			pending_dash = true;
		}
	}
	return out.empty() ? "entry" : out;
}

//---- 旧受領印の鍵 (test-forum-report-legacy-keys.ts) ----

std::vector<std::string> legacy_message_keys(const TestForumCandidate& candidate, const std::string& id, const std::string& title, const std::string& text) {
	const auto clean_title = shared::redact_secrets(title);
	const auto clean_text = shared::redact_secrets(text);
	const auto document_key = sha256(lapilli::json::stringify(Json::array({identity_of(candidate), id, clean_title, clean_text})));
	std::vector<std::string> keys;
	const auto parts = split_review_text(clean_text);
	for (std::size_t index = 0; index < parts.size(); ++index) keys.push_back(sha256(document_key + ":" + std::to_string(index)));
	return keys;
}

std::vector<std::string> legacy_body_keys(const TestForumCandidate& candidate) {
	const auto& detail = candidate.detail;
	return legacy_message_keys(candidate, "body:" + candidate.head_sha, "PR 本文",
		join_lines({identity_of(candidate) + ": " + candidate.title,
					   candidate.head_branch + " → " + (detail && detail->base_ref ? *detail->base_ref : std::string("不明")),
					   "コミット: " + candidate.head_sha, detail && detail->body ? *detail->body : std::string("PR 本文は未取得または未記入です。")},
			"\n\n"));
}

std::vector<std::string> legacy_entry_keys(const TestForumCandidate& candidate, const pr::ReviewReportEntry& entry, const std::string& report_head_sha) {
	const auto attempt = attempt_of(candidate);
	return legacy_message_keys(candidate, attempt + ":" + entry.id, entry.label + " — " + entry.status,
		join_lines({"日時: " + entry.at, "審査: " + attempt + " / コミット: " + report_head_sha, entry.content}, "\n\n"));
}

std::vector<std::string> legacy_no_history_keys(const TestForumCandidate& candidate) {
	return legacy_message_keys(candidate, "legacy:" + attempt_of(candidate), "審査履歴の取得状況", kNoHistoryText);
}

std::vector<std::string> legacy_check_keys(const TestForumCandidate& candidate, const pr::CheckResult& check, std::size_t index) {
	return legacy_message_keys(candidate, "check:" + attempt_of(candidate) + ":" + std::to_string(index), "チェック: " + check.name,
		join_non_empty({"状態: " + check.status, "終了コード: " + (check.exit_code ? js_number(*check.exit_code) : std::string("未取得")),
						   check.reason && !check.reason->empty() ? "理由: " + *check.reason : "",
						   check.output && check.output->truncated ? "出力は Revisor 側で省略されています。以下は保持されている全文です。" : "",
						   check.output ? check.output->text : std::string("出力なし／未取得")},
			"\n\n"));
}

std::vector<std::string> legacy_decision_keys(const TestForumCandidate& candidate) {
	const auto& detail = candidate.detail;
	std::vector<std::string> lines{"状態: " + candidate.check_status, "判定: " + (detail && detail->decision_label ? *detail->decision_label : std::string("未取得")),
		"セキュリティ: " + (detail && detail->security_status ? *detail->security_status : std::string("未取得")),
		"登録チェック: " + (detail && detail->tests_passed ? js_number(*detail->tests_passed) : std::string("?")) + "/" +
			(detail && detail->tests_ran ? js_number(*detail->tests_ran) : std::string("?")) + " passed（スキップを除く）"};
	if (detail) {
		for (const auto& blocker : detail->blockers) lines.push_back("- " + blocker);
		lines.push_back(detail->review_error.value_or(""));
		if (detail->auto_merge) lines.push_back(std::string("マージ: ") + (detail->auto_merge->merged ? "済み" : "見送り") + " — " + detail->auto_merge->reason);
	}
	return legacy_message_keys(candidate, "decision:" + attempt_of(candidate), "審査結果・判断事項", join_non_empty(lines, "\n"));
}

//判定欄に描く値だけ (TS 版 decisionSource)。TS 版の詳細の形 (local_pr_detail_json) から同じ順で拾う。無い鍵は JSON.stringify と同じく省く
Json decision_source(const std::optional<pr::LocalPrDetail>& detail) {
	if (!detail) return nullptr;
	const auto source = pr::local_pr_detail_json(*detail);
	Json out = Json::object();
	const auto copy = [&](const char* key, const char* from, bool null_when_missing) {
		const auto found = source.find(from);
		if (found != source.end() && !found->is_null()) out[key] = *found;
		else if (found != source.end() || null_when_missing) out[key] = nullptr;
	};
	copy("decisionState", "decisionState", false);
	copy("decisionLabel", "decisionLabel", false);
	copy("mergeable", "mergeable", false);
	copy("riskScore", "riskScore", false);
	copy("riskThreshold", "riskThreshold", false);
	copy("riskBandLabel", "riskBandLabel", false);
	copy("mergeRiskFactors", "mergeRiskFactors", true);
	copy("runtimeVerification", "runtimeVerification", true);
	copy("securityStatus", "securityStatus", false);
	copy("testsRan", "testsRan", false);
	copy("checks", source.contains("checks") ? "checks" : "failedTests", false);
	copy("blockers", "blockers", false);
	copy("reviewError", "reviewError", false);
	copy("autoMerge", "autoMerge", false);
	return out;
}

} // namespace

std::vector<ReviewDocument> review_documents(const TestForumCandidate& candidate) {
	const auto& detail = candidate.detail;
	const auto identity = identity_of(candidate);
	const auto attempt = attempt_of(candidate);
	std::vector<ReviewDocument> documents;
	const auto add = [&](Json source, const std::string& title, const std::string& text, const std::string& file_stem, std::vector<std::string> legacy) {
		Json key_source = Json::array({kDocumentKeyVersion, identity});
		for (auto& item : source) key_source.push_back(std::move(item));
		documents.push_back(ReviewDocument{sha256(lapilli::json::stringify(key_source)), std::move(legacy), shared::redact_secrets(title),
			shared::redact_secrets(text), file_stem});
	};
	add(Json::array({"body", candidate.title, candidate.head_branch, detail ? optional_text(detail->base_ref) : Json(nullptr),
			detail ? optional_text(detail->body) : Json(nullptr)}),
		"PR 本文",
		join_lines({identity + ": " + candidate.title, candidate.head_branch + " → " + (detail && detail->base_ref ? *detail->base_ref : std::string("不明")),
					   detail && detail->body ? *detail->body : std::string("PR 本文は未取得または未記入です。")},
			"\n\n"),
		"pr-body", legacy_body_keys(candidate));
	if (detail && detail->review_report) {
		const auto& report = *detail->review_report;
		for (const auto& entry : report.entries) {
			const auto rendered = render_report_entry(entry, report);
			add(Json::array({"entry", attempt, entry.id, entry.kind, entry.label, entry.status, entry.at, entry.content}), rendered.title, rendered.text,
				"review-" + file_slug(entry.id), legacy_entry_keys(candidate, entry, report.head_sha));
		}
	} else {
		add(Json::array({"no-history", attempt}), "審査履歴の取得状況", kNoHistoryText, "review-history", legacy_no_history_keys(candidate));
		if (detail) {
			const auto checks_json = pr::local_pr_detail_json(*detail).value("checks", Json::array());
			for (std::size_t index = 0; index < detail->checks.size(); ++index) {
				const auto& check = detail->checks[index];
				add(Json::array({"check", attempt, index, index < checks_json.size() ? checks_json[index] : Json(nullptr)}), "チェック: " + check.name,
					join_lines(check_sections({report_check_from_result(check)}), "\n"), "check-" + std::to_string(index + 1),
					legacy_check_keys(candidate, check, index));
			}
		}
	}
	add(Json::array({"decision", attempt, candidate.check_status, decision_source(detail)}), "審査結果・判断事項", decision_report_text(candidate),
		"review-decision", legacy_decision_keys(candidate));
	return documents;
}

std::vector<ReviewReportMessage> report_messages(const std::vector<ReviewDocument>& documents) {
	std::vector<ReviewReportMessage> out;
	for (const auto& document : documents) {
		const auto parts = split_review_text(document.text);
		auto title = split_review_text(document.title, 200).front();
		std::replace(title.begin(), title.end(), '\r', ' ');
		std::replace(title.begin(), title.end(), '\n', ' ');
		for (std::size_t index = 0; index < parts.size(); ++index) {
			const auto& text = parts[index];
			ReviewReportMessage message;
			message.key = sha256(document.key + ":" + std::to_string(index));
			message.legacy_keys = document.legacy_message_keys;
			const auto heading = "**" + title + "**" + (parts.size() > 1 ? " (" + std::to_string(index + 1) + "/" + std::to_string(parts.size()) + ")" : "");
			if (utf16_length(text) <= kInlineLimit) {
				message.content = heading + "\n" + text;
			} else {
				message.content = heading + "\n" + split_review_text(text, kPreviewLimit).front() + "\n\n📄 続きを含む全文は添付のテキストで読めます。";
				message.attachment =
					ReportAttachment{document.file_stem + (parts.size() > 1 ? "-" + std::to_string(index + 1) : "") + ".txt", text};
			}
			out.push_back(std::move(message));
		}
	}
	return out;
}

std::optional<std::int64_t> receipt_history_window(const std::vector<ReportReceipt>& receipts, bool legacy_imported) {
	if (!legacy_imported) return 0;
	std::optional<std::int64_t> earliest;
	for (const auto& receipt : receipts) {
		if (receipt.state == "pending" && (!earliest || receipt.attempted_at_ms < *earliest)) earliest = receipt.attempted_at_ms;
	}
	if (!earliest) return std::nullopt;
	return std::max<std::int64_t>(0, *earliest - kReceiptClockSkewMs);
}

namespace {

bool is_same_post(const ThreadReportPost& post, const ReviewReportMessage& message) {
	if (desk::js_trim_all(post.content) != desk::js_trim_all(message.content)) return false;
	if (!message.attachment) return post.attachments.empty();
	if (post.attachments.size() != 1) return false;
	const auto& attachment = post.attachments.front();
	if (attachment.name != message.attachment->name || attachment.size != static_cast<std::int64_t>(message.attachment->text.size())) return false;
	//プレビューと大きさが同じでも後半の違う審査内容を、配送済みと取り違えない
	return attachment.read_text() == message.attachment->text;
}

} // namespace

std::set<std::string> settle_receipts(const std::vector<ReviewReportMessage>& messages, const std::vector<ReportReceipt>& receipts, bool legacy_imported,
	const std::optional<std::vector<ThreadReportPost>>& history, const ThreadReceiptLedger& ledger) {
	std::set<std::string> delivered;
	for (const auto& receipt : receipts) {
		if (receipt.state == "delivered") delivered.insert(receipt.key);
	}
	if (!history) return delivered;
	if (!legacy_imported) {
		std::set<std::string> footers;
		for (const auto& post : *history) {
			if (post.legacy_receipt_key) footers.insert(*post.legacy_receipt_key);
		}
		std::vector<std::string> imported;
		for (const auto& message : messages) {
			if (delivered.contains(message.key) || message.legacy_keys.empty()) continue;
			if (std::all_of(message.legacy_keys.begin(), message.legacy_keys.end(), [&footers](const std::string& key) { return footers.contains(key); })) {
				imported.push_back(message.key);
			}
		}
		ledger.import_legacy(imported);
		delivered.insert(imported.begin(), imported.end());
	}
	std::map<std::string, const ReviewReportMessage*> by_key;
	for (const auto& message : messages) by_key.emplace(message.key, &message);
	//別の受領に結び付いた投稿を、同じ本文の別文書の証拠として二重に使わない
	std::set<std::string> claimed;
	for (const auto& receipt : receipts) {
		if (receipt.message_id) claimed.insert(*receipt.message_id);
	}
	for (const auto& receipt : receipts) {
		if (receipt.state != "pending") continue;
		const auto found = by_key.find(receipt.key);
		const ThreadReportPost* matched = nullptr;
		if (found != by_key.end()) {
			for (const auto& post : *history) {
				if (claimed.contains(post.id) || post.created_at_ms < receipt.attempted_at_ms - kReceiptClockSkewMs) continue;
				if (is_same_post(post, *found->second)) {
					matched = &post;
					break;
				}
			}
		}
		if (matched) {
			claimed.insert(matched->id);
			ledger.mark_delivered(receipt.key, matched->id);
			delivered.insert(receipt.key);
		} else {
			//届いていない (または今の文書に無い)。送るなら pending からやり直す
			ledger.forget(receipt.key);
		}
	}
	return delivered;
}

void deliver_review_documents(const std::vector<ReviewDocument>& documents, const ReviewReportDelivery& delivery) {
	const auto messages = report_messages(documents);
	auto receipts = delivery.read_receipts(messages);
	for (const auto& message : messages) {
		if (receipts.contains(message.key)) continue;
		delivery.send(message);
		receipts.insert(message.key);
	}
}

} // namespace concordia::notify
