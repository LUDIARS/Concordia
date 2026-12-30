// Domain: service-status
// @spec 子会社別のサービス稼働チャンネル
#include "service_status/publisher.hpp"

#include "service_status/render.hpp"

#include <lapilli/json.hpp>

#include <algorithm>
#include <set>

namespace concordia::service_status {

namespace {

using lapilli::json::Json;

constexpr const char* kLedgerKey = "service_status_ledger";
constexpr const char* kPendingKey = "service_status_pending";

struct Ledger {
	std::vector<std::string> pages;
	std::vector<std::string> history;
	Json previous = nullptr;	//TS 版の previous (StatusService の配列か null)。この版は書き戻すだけで使わない
	std::string scope;
};

struct Pending {
	std::string nonce;
	bool page = true;
	std::size_t index = 0;
	std::optional<Json> previous;
};

bool message_id(const Json& value) {
	if (!value.is_string()) return false;
	const auto& text = value.get_ref<const std::string&>();
	if (text.empty() || text.size() > 30) return false;
	return std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

bool only_keys(const Json& object, const std::set<std::string>& allowed) {
	for (const auto& item : object.items()) {
		if (!allowed.contains(item.key())) return false;
	}
	return true;
}

std::optional<std::vector<std::string>> id_list(const Json& object, const char* key, std::size_t max) {
	const auto it = object.find(key);
	if (it == object.end() || !it->is_array() || it->size() > max) return std::nullopt;
	std::vector<std::string> out;
	for (const auto& item : *it) {
		if (!message_id(item)) return std::nullopt;
		out.push_back(item.get<std::string>());
	}
	return out;
}

//StatusService の配列の形 (TS 版 StatusServiceSchema)
bool services_shape(const Json& value) {
	if (!value.is_array() || value.size() > 1000) return false;
	static const std::set<std::string> keys{"siteId", "code", "name", "project", "repository", "state", "checkedAt"};
	for (const auto& item : value) {
		if (!item.is_object() || !only_keys(item, keys) || item.size() != keys.size()) return false;
		for (const char* key : {"siteId", "code", "name"}) {
			if (!item[key].is_string() || item[key].get_ref<const std::string&>().empty()) return false;
		}
		for (const char* key : {"project", "repository"}) {
			if (!item[key].is_null() && !item[key].is_string()) return false;
		}
		static const std::set<std::string> states{"up", "down", "unknown", "unmonitored"};
		if (!item["state"].is_string() || !states.contains(item["state"].get<std::string>())) return false;
		if (!item["checkedAt"].is_null() && !(item["checkedAt"].is_number() && item["checkedAt"].get<double>() >= 0)) return false;
	}
	return true;
}

Ledger read_ledger(const StatusStore& store) {
	const auto raw = store.get(kLedgerKey);
	if (!raw || raw->empty()) return {};
	const auto parsed = lapilli::json::try_parse(*raw);
	const auto fail = [] { return StatusPublishError("invalid_service_status_ledger"); };
	if (!parsed || !parsed->is_object() || !only_keys(*parsed, {"pages", "history", "previous", "scope"})) throw fail();
	Ledger ledger;
	auto pages = id_list(*parsed, "pages", 1000);
	auto history = id_list(*parsed, "history", 50);
	if (!pages || !history) throw fail();
	ledger.pages = std::move(*pages);
	ledger.history = std::move(*history);
	const auto previous = parsed->find("previous");
	if (previous == parsed->end() || !(previous->is_null() || services_shape(*previous))) throw fail();
	ledger.previous = *previous;
	const auto scope = parsed->find("scope");
	if (scope == parsed->end() || !scope->is_string() || scope->get_ref<const std::string&>().size() > 4000000) throw fail();
	ledger.scope = scope->get<std::string>();
	return ledger;
}

void save_ledger(const StatusStore& store, const Ledger& ledger) {
	Json out = Json::object();
	out["pages"] = ledger.pages;
	out["history"] = ledger.history;
	out["previous"] = ledger.previous;
	out["scope"] = ledger.scope;
	store.set(kLedgerKey, lapilli::json::stringify(out));
}

std::optional<Pending> read_pending(const StatusStore& store) {
	const auto raw = store.get(kPendingKey);
	if (!raw || raw->empty()) return std::nullopt;
	const auto parsed = lapilli::json::try_parse(*raw);
	const auto fail = [] { return StatusPublishError("invalid_service_status_pending"); };
	if (!parsed || !parsed->is_object() || !only_keys(*parsed, {"nonce", "kind", "index", "previous"})) throw fail();
	Pending pending;
	const auto nonce = parsed->find("nonce");
	if (nonce == parsed->end() || !nonce->is_string()) throw fail();
	pending.nonce = nonce->get<std::string>();
	if (pending.nonce.size() != 24 ||
		!std::all_of(pending.nonce.begin(), pending.nonce.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); })) {
		throw fail();
	}
	const auto kind = parsed->find("kind");
	if (kind == parsed->end() || !kind->is_string() || (*kind != "page" && *kind != "history")) throw fail();
	pending.page = *kind == "page";
	const auto index = parsed->find("index");
	if (index == parsed->end() || !index->is_number_integer() || index->get<long long>() < 0 || index->get<long long>() > 1000) throw fail();
	pending.index = static_cast<std::size_t>(index->get<long long>());
	if (const auto previous = parsed->find("previous"); previous != parsed->end()) {
		if (!services_shape(*previous)) throw fail();
		pending.previous = *previous;
	}
	return pending;
}

void write_pending(const StatusStore& store, const std::string& nonce, std::size_t index) {
	Json out = Json::object();
	out["nonce"] = nonce;
	out["kind"] = "page";
	out["index"] = index;
	store.set(kPendingKey, lapilli::json::stringify(out));
}

} // namespace

StatusPublisher::StatusPublisher(StatusStore store, StatusChannelPort channel, std::function<std::string()> new_nonce)
	: store_(std::move(store)), channel_(std::move(channel)), new_nonce_(std::move(new_nonce)) {}

void StatusPublisher::refresh(const std::optional<StatusProjection>& projection, const std::string& scope, const std::function<bool()>& stopped) {
	if (stopped()) return;
	bool expected = false;
	if (!busy_.compare_exchange_strong(expected, true)) return;
	struct Release {
		std::atomic<bool>& flag;
		~Release() { flag = false; }
	} release{busy_};

	Ledger ledger = read_ledger(store_);
	if (stopped()) return;
	//応答の失われた送信を、送る前に覚えた nonce で探して台帳へ戻す
	if (const auto pending = read_pending(store_)) {
		const auto id = channel_.find_nonce(pending->nonce);
		if (!id) throw StatusPublishError("service_status_send_unknown_manual_reconciliation_required");
		if (pending->page) {
			if (ledger.pages.size() <= pending->index) ledger.pages.resize(pending->index + 1);
			ledger.pages[pending->index] = *id;
		} else if (std::find(ledger.history.begin(), ledger.history.end(), *id) == ledger.history.end()) {
			ledger.history.push_back(*id);
		}
		if (pending->previous) ledger.previous = *pending->previous;
		save_ledger(store_, ledger);
		store_.set(kPendingKey, "");
	}
	if (stopped()) return;
	//古い履歴は観測が読めないときでも消す。1 通ずつ消してから覚え直す
	while (!ledger.history.empty()) {
		if (stopped()) return;
		channel_.remove(ledger.history.front());
		ledger.history.erase(ledger.history.begin());
		save_ledger(store_, ledger);
	}
	ledger.previous = nullptr;
	save_ledger(store_, ledger);
	if (scope != ledger.scope) {
		//見せる範囲が変わっても、持っている投稿をその場で書き換える (書き換えは通知を鳴らさない)
		ledger.history.clear();
		ledger.previous = nullptr;
		ledger.scope = scope;
		save_ledger(store_, ledger);
	}
	const auto send = [this, &ledger](const std::string& content, std::size_t index) {
		const auto nonce = new_nonce_();
		write_pending(store_, nonce, index);
		const auto id = channel_.send(content, nonce);
		if (ledger.pages.size() <= index) ledger.pages.resize(index + 1);
		ledger.pages[index] = id;
		save_ledger(store_, ledger);
		store_.set(kPendingKey, "");
	};
	const auto pages = status_pages(projection);
	for (std::size_t index = 0; index < pages.size(); ++index) {
		if (stopped()) return;
		const std::string id = index < ledger.pages.size() ? ledger.pages[index] : std::string();
		if (!id.empty()) {
			if (!channel_.edit(id, pages[index])) send(pages[index], index);
		} else {
			send(pages[index], index);
		}
	}
	for (std::size_t index = pages.size(); index < ledger.pages.size(); ++index) {
		if (stopped()) return;
		channel_.remove(ledger.pages[index]);
	}
	if (ledger.pages.size() > pages.size()) ledger.pages.resize(pages.size());
	save_ledger(store_, ledger);
}

} // namespace concordia::service_status
