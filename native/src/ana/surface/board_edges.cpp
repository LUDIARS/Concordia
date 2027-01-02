// Domain: ana-engine
#include "ana/surface/board_edges.hpp"

#include "ana/surface/cards.hpp"

#include <utility>

namespace concordia::ana::surface::monad {

using lapilli::sqlite::Statement;
using lapilli::sqlite::Transaction;
using lapilli::sqlite::TransactionMode;

namespace {

//仕事の ID は、実行を引くための表 (ana_lookup) にもう入っている
constexpr const char* kOpenRuns = "SELECT r.id, r.body, w.body FROM ana_lookup l JOIN ana_records r ON r.kind = 'run' AND r.id = l.id "
	"LEFT JOIN ana_lookup x ON x.kind = 'run' AND x.id = l.id AND x.scope = 'work' LEFT JOIN ana_records w ON w.kind = 'work' AND w.id = x.value "
	"WHERE l.kind = 'run' AND l.scope = 'open' AND l.value = '1' ORDER BY r.row_id";
constexpr const char* kRecentRuns = "SELECT r.id, r.body, w.body, EXISTS (SELECT 1 FROM ana_lookup o WHERE o.kind = 'run' AND o.id = r.id AND o.scope = 'open') FROM (SELECT row_id, id, body FROM ana_records WHERE kind = 'run' ORDER BY row_id DESC LIMIT ?) r "
	"LEFT JOIN ana_lookup x ON x.kind = 'run' AND x.id = r.id AND x.scope = 'work' LEFT JOIN ana_records w ON w.kind = 'work' AND w.id = x.value ORDER BY r.row_id DESC";
constexpr const char* kOpenDecisions = "SELECT r.id, r.body FROM ana_lookup l JOIN ana_records r ON r.kind = 'decision' AND r.id = l.id WHERE l.kind = 'decision' AND l.scope = 'open' AND l.value = '1' ORDER BY r.row_id";
constexpr const char* kCards = "SELECT id, source_kind, source_key, summary, state = 'open', link, human_action, owner_user_id, card_kind = 'human_action' FROM control_cards WHERE source_kind IN (?, ?) AND state <> 'closed'";
constexpr const char* kCloseReason = "source_resolved";

std::string_view text_of(const std::unordered_map<std::string, std::string>& texts, const std::string& key) {
	const auto at = texts.find(key);
	return at == texts.end() ? std::string_view() : std::string_view(at->second);
}

} // namespace

std::int64_t BoardEdges::version() {
	return ledger_.prepare("PRAGMA data_version").first([](const Statement& row) { return row.column_int64(0); }).value_or(0);
}

std::shared_ptr<const FlowDefinition> BoardEdges::flow(const std::string& digest) {
	if (const auto at = flows_.find(digest); at != flows_.end()) return at->second;
	const auto text = ledger_.prepare("SELECT body FROM ana_records WHERE kind = 'flow' AND id = ?").bind_all(digest).first([](const Statement& row) { return row.column_text(0); });
	auto parsed = text ? parse_flow(lapilli::json::parse(*text)) : std::unexpected(ContractError{});
	if (!parsed) return nullptr;
	return flows_.emplace(digest, std::make_shared<const FlowDefinition>(std::move(*parsed))).first->second;
}

RunSeen BoardEdges::parse(Raw& raw, const Texts& decisions) {
	RunSeen out;
	out.run = run_from(lapilli::json::parse(raw.run));
	raw.waiting = out.run.step.decision;
	raw.decision = text_of(decisions, raw.waiting);
	if (!raw.work.empty()) out.work = work_from(lapilli::json::parse(raw.work));
	if (!raw.decision.empty()) out.decision = decision_from(lapilli::json::parse(raw.decision));
	out.flow = flow(out.run.flow_digest);
	if (out.decision && out.decision->pin) out.action = ports_.action(*out.decision->pin);
	raw.unread = out.decision && out.decision->pin && !out.action;
	return out;
}

Row BoardEdges::row_of(const std::string& id) {
	const auto [at, fresh] = rows_.try_emplace(id, 0);
	if (!fresh) return at->second;
	if (spare_.empty()) {
		raw_.emplace_back();
		return at->second = static_cast<Row>(raw_.size() - 1);
	}
	at->second = spare_.back();
	spare_.pop_back();
	return at->second;
}

Row BoardEdges::compare(const Statement& found, const Texts& decisions, RunsChange& out) {
	const auto row = row_of(found.column_text(0));
	auto& raw = raw_[row];
	auto run = found.column_text(1), work = found.column_text(2);
	if (raw.run == run && raw.work == work && raw.decision == text_of(decisions, raw.waiting)) return row;
	raw.run = std::move(run);
	raw.work = std::move(work);
	out.seen.put(row, parse(raw, decisions));
	return row;
}

RunsChange BoardEdges::look() {
	RunsChange out;
	const auto now = version();
	if (now == open_version_) {
		//宣言は 1 度引ければ変わらない。まだ引けていない物だけ、聞き直す
		for (Row row = 0; row < raw_.size(); ++row) {
			auto& raw = raw_[row];
			if (!raw.unread) continue;
			if (auto seen = parse(raw, {{raw.waiting, raw.decision}}); seen.action) out.seen.put(row, std::move(seen));
		}
		return out;
	}
	Transaction same_time(ledger_, TransactionMode::deferred);
	Texts decisions;
	std::vector<std::string> asked;
	ledger_.prepare(kOpenDecisions).for_each([&](const Statement& found) {
		asked.push_back(found.column_text(0));
		decisions.emplace(asked.back(), found.column_text(1));
	});
	Rows order;
	std::unordered_map<std::string_view, Row> waiting;
	ledger_.prepare(kOpenRuns).for_each([&](const Statement& found) {
		const auto row = compare(found, decisions, out);
		raw_[row].open = raw_[row].here = true;
		order.push_back(row);
	});
	same_time.commit();
	std::erase_if(rows_, [&](const auto& one) {
		auto& raw = raw_[one.second];
		if (std::exchange(raw.here, false) || !raw.open) return false;
		raw = {};
		out.seen.put(one.second, std::nullopt);
		spare_.push_back(one.second);
		return true;
	});
	for (const auto row : order) {
		if (!raw_[row].decision.empty()) waiting.emplace(raw_[row].waiting, row);
	}
	Rows questions;
	for (const auto& key : asked) {
		if (const auto at = waiting.find(key); at != waiting.end()) questions.push_back(at->second);
	}
	out.order = std::move(order);
	out.questions = std::move(questions);
	open_version_ = now;
	return out;
}

RunsChange BoardEdges::look_ended(const std::int64_t& limit) {
	RunsChange out;
	const auto now = version();
	if (now == ended_version_ && limit == ended_limit_) return out;
	//件数の外に出た行も残す。広い件数でもう 1 度聞かれた時に使える
	Rows ended;
	ledger_.prepare(kRecentRuns).bind_all(limit).for_each([&](const Statement& found) {
		if (found.column_int64(3) == 0) ended.push_back(compare(found, {}, out));	//0 でなければ、まだ開いている
	});
	out.ended = std::move(ended);
	ended_version_ = now;
	ended_limit_ = limit;
	return out;
}

KeptCards BoardEdges::read_cards() {
	KeptCards out;
	cards_.prepare(kCards).bind_all(kDecisionCards, kAttentionCards).for_each([&](const Statement& row) {
		out.cards.push_back(Kept{row.column_text(0), row.column_text(1), row.column_text(2), row.column_text(3), row.column_int64(4) != 0, row.column_optional<std::string>(5), row.column_optional<std::string>(6),
			row.column_optional<std::string>(7), row.column_int64(8) != 0 ? control_cards::CardKind::human_action : control_cards::CardKind::human_judgment});
	});
	return out;
}

void BoardEdges::keep_cards(const Deeds& deeds) {
	for (const auto& item : deeds.open) ports_.cards.open(ports_.new_id(), item, deeds.at);
	for (const auto& one : deeds.refresh) ports_.cards.refresh(one.id, one.item, deeds.at);
	for (const auto& id : deeds.close) ports_.cards.close(id, kCloseReason, deeds.at);
}

MayAnswer BoardEdges::may_answer(const Asker& asker, const std::vector<Question>& lines, const Rows& order) {
	MayAnswer out{std::vector<std::uint8_t>(lines.size())};
	for (const auto row : order) {
		if (asker.verified && row < lines.size()) out.row[row] = static_cast<std::uint8_t>(ports_.has_role(asker.id, lines[row].role, lines[row].project));
	}
	return out;
}

} // namespace concordia::ana::surface::monad
