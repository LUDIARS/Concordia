// Domain: runtime-orchestration
#include "app/proposal_dictionary.hpp"

#include "dictionary/inject_editor.hpp"
#include "dictionary/memories.hpp"
#include "dictionary/rules.hpp"
#include "dictionary/secret_scan.hpp"
#include "dictionary/sharing.hpp"

namespace concordia::app {

using lapilli::json::Json;
using nexus::DictionaryEntry;
using nexus::DictionaryWriteResult;
using Status = DictionaryWriteResult::Status;

namespace {

DictionaryWriteResult written(std::string version) { return {Status::written, std::move(version), {}}; }
DictionaryWriteResult conflict() { return {Status::conflict, {}, {}}; }
DictionaryWriteResult refused(std::string reason) { return {Status::refused, {}, std::move(reason)}; }

//Cc が初めから持つ差し込みの文か (書く所が別にある)
bool builtin_inject(const std::string& kind, const std::string& key) { return kind == "inject" && dictionary::find_inject_definition(key) != nullptr; }

DictionaryEntry entry(const Json& row, const char* version, const char* content) { return {row.at(version).get<std::string>(), row.at(content).get<std::string>()}; }
DictionaryEntry rule_entry(const Json& row) { return {std::to_string(row.at("revision").get<std::int64_t>()), row.at("instructions").get<std::string>()}; }

} // namespace

std::optional<DictionaryEntry> ProposalDictionary::current(const std::string& kind, const std::string& key) {
	if (builtin_inject(kind, key)) return entry(dictionary::InjectEditor(sharing_, clock_, false).get(key), "revision", "content");
	if (kind == "skill" || kind == "inject") {
		const auto row = dictionary::find_shared(sharing_, kind, key);
		return row && row->at("removed") == Json(0) ? std::optional(entry(*row, "sha256", "content")) : std::nullopt;
	}
	if (kind == "memory") {
		const auto row = dictionary::find_memory(memories_, key);
		return row ? std::optional(entry(*row, "version", "content")) : std::nullopt;
	}
	if (kind != "rule") return std::nullopt;
	const auto row = dictionary::find_rule(dictionary_, key);
	return row && row->at("removed_at").is_null() ? std::optional(rule_entry(*row)) : std::nullopt;
}

DictionaryWriteResult ProposalDictionary::write(const nexus::DictionaryWrite& change) {
	if (const auto secret = dictionary::find_secret(std::string_view(change.content))) return refused("the content looks like it holds a secret: " + secret->reason);
	if (builtin_inject(change.kind, change.key)) return write_builtin_inject(change);
	if (change.kind == "skill" || change.kind == "inject") return write_shared(change);
	if (change.kind == "rule") return write_rule(change);
	if (change.kind != "memory") return refused("the dictionary for " + change.kind + " is not connected");
	const auto row = dictionary::write_memory(memories_, clock_.now_ms(), {change.key, change.base_version, change.content, change.proposal, change.site_id, change.actor});
	return row ? written(row->at("version").get<std::string>()) : conflict();
}

DictionaryWriteResult ProposalDictionary::write_shared(const nexus::DictionaryWrite& change) {
	const auto latest = dictionary::find_shared(sharing_, change.kind, change.key);
	const bool alive = latest && latest->at("removed") == Json(0);
	if ((alive ? org::text_of(*latest, "sha256") : std::nullopt) != change.base_version) return conflict();
	//題と要約は提案に無いので、今の物を引き継ぐ
	const dictionary::Draft draft{change.kind, change.key, latest ? latest->at("title").get<std::string>() : change.key, latest ? latest->at("summary").get<std::string>() : "", change.content};
	const auto result = dictionary::publish_shared(sharing_, draft, latest ? latest->at("version").get<std::int64_t>() : 0, {clock_.now_ms(), change.actor, "proposal " + change.proposal});
	if (result.error == "version_conflict") return conflict();
	return result.ok() ? written(result.row.at("sha256").get<std::string>()) : refused(result.error);
}

DictionaryWriteResult ProposalDictionary::write_builtin_inject(const nexus::DictionaryWrite& change) {
	if (!change.base_version) return conflict();
	try {
		const auto now = dictionary::InjectEditor(sharing_, clock_, true).put(change.key, change.content, {*change.base_version, std::nullopt});
		return written(now.at("revision").get<std::string>());
	} catch (const dictionary::InjectError& error) {
		return error.status == 409 ? conflict() : refused(error.what());
	}
}

DictionaryWriteResult ProposalDictionary::write_rule(const nexus::DictionaryWrite& change) {
	const auto now = clock_.now_ms() / 1000;
	const auto note = "proposal " + change.proposal + " accepted by " + change.actor;
	const auto current = dictionary::find_rule(dictionary_, change.key);
	if (current && !current->at("removed_at").is_null()) return refused("the rule was removed from the dictionary");
	if (!current) {
		if (change.base_version) return conflict();
		//動かす条件は提案に無いので、切ったままの案として作る。人が画面で条件を入れて点ける
		const Json rule{{"id", change.key}, {"description", nullptr}, {"trigger_type", "event"}, {"tick_sec", nullptr}, {"event_kind", "*"}, {"conditions", "[]"}, {"instructions", change.content},
			{"target", nullptr}, {"cooldown_sec", 60}, {"config_version", 1}, {"execution_mode", "legacy-observe"}, {"action_config", nullptr}, {"subsidiary_id", nullptr}};
		if (const auto reason = dictionary::review_rule(rule)) return refused(*reason);
		const auto row = dictionary::insert_rule(dictionary_, now, rule, false);
		dictionary::log_rule(dictionary_, now, change.key, "add", note + " (disabled)");
		return written(rule_entry(row).version);
	}
	if (rule_entry(*current).version != change.base_version) return conflict();
	if (current->at("config_version") == 2) return refused("patrol rules are read-only in Cc (C++)");
	auto rule = *current;
	rule["instructions"] = change.content;
	if (const auto reason = dictionary::review_rule(rule)) return refused(*reason);
	const auto row = dictionary::revise_rule(dictionary_, now, change.key, current->at("revision").get<std::int64_t>(), rule, note);
	if (!row) return conflict();
	dictionary::log_rule(dictionary_, now, change.key, "add", note);
	return written(rule_entry(*row).version);
}

} // namespace concordia::app
