// Domain: service-chain
// 試験の相手: チェーンで答える操作を、Celeritas の ChainService の上で台本どおりに進めるサービス。どの操作かは、使う側が渡す。
// 受け付けた物は記録に残し、作り直すと同じ記録から始める (相手の再起動)。鍵は試験のたびに作る使い捨て。
#pragma once
#include "chain/json_bridge.hpp"
#include "chain/service_link.hpp"
#include "shared/text.hpp"
#include "throwaway_key.hpp"

#include <celeritas/chain_service.hpp>
#include <celeritas/node.hpp>

#include <lapilli/test/check.hpp>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace concordia::test {

//Thread-safety: thread-safe。台本 (公開の値) は open の前に入れる
class FakeChains {
public:
	struct Entrance {
		std::uint16_t number;
		std::string name;
		std::int64_t timeout_ms;
	};
	struct Contract {
		const char* service;
		std::uint16_t version;
		celeritas::ContractErrors errors;
		std::vector<Entrance> entrances;
	};
	struct Order {
		portus::ChainKey key;
		std::uint16_t operation = 0;
		lapilli::Json params;
	};
	std::function<std::optional<celeritas::Refusal>(const lapilli::Json& params)> check;
	std::string own_key = new_key();
	std::string caller_key = new_key();
	std::string local_name = "cc-test-" + shared::random_uuid();
	std::string accepted_auth = "test-service-credential";

	std::vector<celeritas::Operation> single;	//一度だけ答える操作

	explicit FakeChains(Contract contract) : contract_(std::move(contract)) {}
	~FakeChains() { close(); }
	FakeChains(const FakeChains&) = delete;
	FakeChains& operator=(const FakeChains&) = delete;
	[[nodiscard]] const char* service() const { return contract_.service; }

	void open() {
		celeritas::ChainServiceOptions host;
		host.save = [this](const portus::ChainRecord& record) {
			const std::lock_guard lock(mutex_);
			records_.insert_or_assign(record.key, record);
			return true;
		};
		chains_ = std::make_unique<celeritas::ChainService>(std::move(host));
		celeritas::NodeOptions options;
		options.service = contract_.service;
		options.identity = identity_of(own_key);
		options.local_name = local_name;
		options.peer_check = [known = fingerprint(caller_key)](const celeritas::PeerKey& key) {
			return key.sha256 == known ? std::optional<std::string>("concordia") : std::nullopt;
		};
		options.verify = [this](const celeritas::Credentials& credentials) -> std::optional<celeritas::Caller> {
			const std::lock_guard lock(mutex_);
			if (credentials.service_auth != accepted_auth) return std::nullopt;
			return celeritas::Caller{.service = credentials.connected_service, .subject = {}};
		};
		std::vector<celeritas::ChainEntrance> entrances;
		for (const auto& row : contract_.entrances) entrances.push_back(entrance(row));
		options.operations = chains_->operations(std::move(entrances));
		options.operations.insert(options.operations.end(), single.begin(), single.end());
		const auto kept = [this] {
			const std::lock_guard lock(mutex_);
			return records_;	//戻している間にも save が呼ばれる
		}();
		for (const auto& [key, record] : kept) {
			for (const auto& row : contract_.entrances) {
				if (row.number == record.operation && !chains_->restore(record, declared(row))) throw std::runtime_error("fake service: restore");
			}
		}
		auto started = celeritas::Node::start(std::move(options));
		if (!started.node) throw std::runtime_error("fake service: " + std::string(celeritas::to_string(started.error)) + " " + started.detail);
		node_ = std::move(started.node);
	}
	void close() {
		if (node_) node_->stop();
		if (chains_) chains_->stop();
		node_.reset();
		chains_.reset();
	}

	//新しく始めた仕事 (来るまで待つ)
	Order order(std::size_t index) {
		std::unique_lock lock(mutex_);
		LAPILLI_CHECK(changed_.wait_for(lock, std::chrono::seconds(60), [&] { return orders_.size() > index; }));
		return orders_[index];
	}
	std::size_t orders() {
		const std::lock_guard lock(mutex_);
		return orders_.size();
	}

	void data(const Order& order, const lapilli::Json& value) {
		advance(order, [&](portus::ChainTree& tree, std::int64_t now) { return tree.set_data(chain::to_portus(value), now); });
	}
	void unit(const Order& order, const std::string& name, const std::optional<lapilli::Json>& result = std::nullopt) {
		advance(order, [&](portus::ChainTree& tree, std::int64_t now) {
			const auto added = add(tree, order, name, now);
			if (result && tree.set_result(added, chain::to_portus(*result)) != portus::ChainChange::ok) throw std::runtime_error("fake service: result");
			return tree.finish(added, now, portus::UnitEffect::none);
		});
	}
	//相手が途中で再起動した時の、残っていたチェーンの終わり方
	void interrupt(const Order& order) {
		advance(order, [&](portus::ChainTree& tree, std::int64_t now) {
			return tree.fail(order.key.call, portus::ChainProblem{"interrupted", false, {}}, portus::UnitEffect::unknown, now);
		});
	}
	//単位の失敗で根も失敗する
	void fail(const Order& order, const std::string& name, const std::string& kind, portus::UnitEffect effect = portus::UnitEffect::none, bool retryable = false) {
		advance(order, [&](portus::ChainTree& tree, std::int64_t now) {
			const auto added = add(tree, order, name, now);
			return tree.fail(added, portus::ChainProblem{kind, retryable, {}}, effect, now);
		});
		advance(order, [&](portus::ChainTree& tree, std::int64_t now) { return tree.finish(order.key.call, now); });
	}
	void succeed(const Order& order, const lapilli::Json& value) {
		data(order, value);
		advance(order, [&](portus::ChainTree& tree, std::int64_t now) { return tree.finish(order.key.call, now, portus::UnitEffect::committed); });
	}

private:
	[[nodiscard]] portus::ChainOperation declared(const Entrance& entrance) const {
		portus::ChainOperation out;
		out.operation = entrance.number;
		out.contract_version = contract_.version;
		out.root_name = entrance.name;
		out.wait_ms = 50;
		out.timeout_ms = entrance.timeout_ms;
		out.durable = true;
		return out;
	}
	celeritas::ChainEntrance entrance(const Entrance& row) {
		celeritas::ChainEntrance out;
		out.declaration = declared(row);
		out.errors = contract_.errors;
		out.check = [this](const celeritas::Request& request) { return check ? check(chain::from_portus(request.params)) : std::nullopt; };
		out.begin = [this, number = row.number](const portus::ChainKey& key, const celeritas::Request& request) {
			const Order order{key, number, chain::from_portus(request.params)};
			advance(order, [&](portus::ChainTree& tree, std::int64_t now) { return tree.start(key.call, now); });
			{
				const std::lock_guard lock(mutex_);
				orders_.push_back(order);
			}
			changed_.notify_all();
		};
		return out;
	}
	static std::string add(portus::ChainTree& tree, const Order& order, const std::string& name, std::int64_t now) {
		portus::UnitSpec spec;
		spec.name = name;
		spec.start = true;
		const auto added = tree.add(order.key.call, spec, now);
		if (added.change != portus::ChainChange::ok) throw std::runtime_error("fake service: add " + name);
		return added.unit;
	}
	void advance(const Order& order, const std::function<portus::ChainChange(portus::ChainTree&, std::int64_t)>& act) {
		auto change = portus::ChainChange::no_unit;
		chains_->advance(order.key, [&](portus::ChainTree& tree, std::int64_t now) { change = act(tree, now); });
		if (change != portus::ChainChange::ok) throw std::runtime_error("fake service: the script does not fit the tree");
	}

	const Contract contract_;
	std::mutex mutex_;
	std::condition_variable changed_;
	std::vector<Order> orders_;
	std::map<portus::ChainKey, portus::ChainRecord> records_;
	std::unique_ptr<celeritas::ChainService> chains_;
	std::unique_ptr<celeritas::Node> node_;
};

inline std::unique_ptr<celeritas::Node> caller_node(const FakeChains& fake) {
	celeritas::NodeOptions options;
	options.service = chain::kSelfService;
	options.identity = identity_of(fake.caller_key);
	options.peer_check = [known = fingerprint(fake.own_key), service = std::string(fake.service())](const celeritas::PeerKey& key) {
		return key.sha256 == known ? std::optional(service) : std::nullopt;
	};
	options.local = false;
	auto started = celeritas::Node::start(std::move(options));
	if (!started.node) throw std::runtime_error("caller: " + started.detail);
	return std::move(started.node);
}

} // namespace concordia::test
