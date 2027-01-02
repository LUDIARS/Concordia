// Domain: ana-engine
#include "ana/surface/board_edges.hpp"

#include "ana/surface/cards.hpp"

#include <algorithm>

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

} // namespace

BoardEdges::BoardEdges(lapilli::sqlite::Database ledger, lapilli::sqlite::Database cards, BoardPorts ports)
	: ledger_(std::move(ledger)), cards_(std::move(cards)), ports_(std::move(ports)) {}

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

RunSeen BoardEdges::parse(Shelf& shelf, Row row, const std::unordered_map<std::string, std::string>* decisions) {
	auto& raw = shelf.raw[row];
	RunSeen out;
	out.run = run_from(lapilli::json::parse(raw.run));
	shelf.waiting[row] = out.run.step.decision;
	if (decisions != nullptr) {
		const auto at = decisions->find(shelf.waiting[row]);
		raw.decision = at == decisions->end() ? std::string() : at->second;
	}
	if (!raw.work.empty()) out.work = work_from(lapilli::json::parse(raw.work));
	if (!raw.decision.empty()) out.decision = decision_from(lapilli::json::parse(raw.decision));
	out.flow = flow(out.run.flow_digest);
	if (out.decision && out.decision->pin) out.action = ports_.action(*out.decision->pin);
	shelf.unread[row] = static_cast<std::uint8_t>(out.decision && out.decision->pin && !out.action);
	return out;
}

Row BoardEdges::row_of(Shelf& shelf, const std::string& id) {
	const auto [at, fresh] = shelf.rows.try_emplace(id, 0);
	if (!fresh) return at->second;
	if (shelf.spare.empty()) {
		at->second = static_cast<Row>(shelf.raw.size());
		shelf.raw.emplace_back();
		shelf.waiting.emplace_back();
		shelf.unread.push_back(0);
	} else {
		at->second = shelf.spare.back();
		shelf.spare.pop_back();
	}
	return at->second;
}

void BoardEdges::compare(Shelf& shelf, Row row, std::string run, std::string work, const std::unordered_map<std::string, std::string>& decisions, RunsChange& out) {
	auto& raw = shelf.raw[row];
	if (raw.run == run && raw.work == work) {
		const auto at = decisions.find(shelf.waiting[row]);
		if (raw.decision == (at == decisions.end() ? std::string_view() : std::string_view(at->second))) return;
	}
	raw.run = std::move(run);
	raw.work = std::move(work);
	out.seen.emplace_back(parse(shelf, row, &decisions));
	out.rows.push_back(row);
}

RunsChange BoardEdges::look() {
	RunsChange out;
	const auto now = version();
	if (now == open_.version) {
		//宣言は 1 度引ければ変わらない。まだ引けていない物だけ、聞き直す
		for (Row row = 0; row < open_.unread.size(); ++row) {
			if (open_.unread[row] == 0) continue;
			auto seen = parse(open_, row, nullptr);
			if (!seen.action) continue;
			out.rows.push_back(row);
			out.seen.emplace_back(std::move(seen));
		}
		return out;
	}
	Transaction same_time(ledger_, TransactionMode::deferred);
	std::unordered_map<std::string, std::string> decisions;	//鍵 → 中身
	std::vector<std::string> asked;
	ledger_.prepare(kOpenDecisions).for_each([&](const Statement& row) {
		asked.push_back(row.column_text(0));
		decisions.emplace(asked.back(), row.column_text(1));
	});
	std::vector<std::uint8_t> here(open_.raw.size(), 0);
	std::unordered_map<std::string_view, Row> waiting;
	ledger_.prepare(kOpenRuns).for_each([&](const Statement& row) {
		const auto at = row_of(open_, row.column_text(0));
		if (here.size() <= at) here.resize(at + 1);
		here[at] = 1;
		out.order.push_back(at);
		compare(open_, at, row.column_text(1), row.column_text(2), decisions, out);
	});
	same_time.commit();
	std::erase_if(open_.rows, [&](const auto& one) {
		const auto row = one.second;
		if (here[row] != 0) return false;
		out.rows.push_back(row);
		out.seen.emplace_back();
		open_.raw[row] = {};
		open_.waiting[row].clear();
		open_.unread[row] = 0;
		open_.spare.push_back(row);
		return true;
	});
	out.moved = !out.rows.empty();
	for (const auto row : out.order) {
		if (!open_.raw[row].decision.empty()) waiting.emplace(open_.waiting[row], row);
	}
	for (const auto& key : asked) {
		if (const auto at = waiting.find(key); at != waiting.end()) out.questions.push_back(at->second);
	}
	open_.version = now;
	return out;
}

RunsChange BoardEdges::look_ended(const std::int64_t& limit) {
	RunsChange out;
	const auto now = version();
	if (now == ended_.version && limit == ended_limit_) return out;
	//件数の外に出た行も残す。広い件数でもう 1 度聞かれた時に使える
	ledger_.prepare(kRecentRuns).bind_all(limit).for_each([&](const Statement& row) {
		if (row.column_int64(3) != 0) return;	//まだ開いている
		const auto at = row_of(ended_, row.column_text(0));
		out.order.push_back(at);
		compare(ended_, at, row.column_text(1), row.column_text(2), {}, out);
	});
	out.moved = true;
	ended_.version = now;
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

MayAnswer BoardEdges::may_answer(const Asker& asker, const Lines& questions) {
	MayAnswer out;
	out.row.resize(questions.text.size());
	if (!asker.verified) return out;
	for (const auto row : questions.order) out.row[row] = static_cast<std::uint8_t>(ports_.has_role(asker.id, questions.role[row], questions.project[row]));
	return out;
}

} // namespace concordia::ana::surface::monad
