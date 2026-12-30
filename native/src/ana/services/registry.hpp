// Domain: ana-engine
// 登録簿: どのサービスがどの主題に答えるかと、今どこまで許すか (中継改訂案 §5、共通 IF 案 §4)。
//   - 宣言は提供者から集めて検査したものだけを使う。宣言から許可は増えない。許可はここへ登録した分だけ
//   - 1 つの主題に答える提供者が 2 つ以上なら、どちらも選ばない
//   - 新しい宣言は新しい run から使い、進行中の run は固定した版のまま引ける
// Thread-safety: thread-safe。提供者への問い合わせの間は鍵を持たない
#pragma once
#include "ana/services/provider.hpp"

#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace concordia::ana {

struct ProviderEntry {
	std::string service;
	std::shared_ptr<ProviderClient> client;
	//頼んでよい主題と、対象のプロジェクト。空なら何も許さない ("*" は全部のプロジェクト)
	std::set<std::string> subjects;
	std::set<std::string> projects;
	//人の承認が要る書込を頼んでよいか。提供者が承認を独立に確かめる方法が決まるまで、実サービスでは false (U16)
	bool approved_writes = false;
	//人の承認を挟まずに書込を頼んでよいか。範囲と回数を人の登録で縛る提供者 (session-runs) のためだけの口で、開くかは利用者が決める
	bool registered_writes = false;
};

class ServiceRegistry {
public:
	//同じサービスの登録は置き換える
	void add(ProviderEntry entry);

	//稼働中の宣言を取り、検査して採用する。前の宣言と矛盾すれば採用せず理由を返す
	std::optional<ContractError> refresh(const std::string& service, const Context& context);
	//固定した宣言を戻す (再起動の後。進行中の run が使う分)
	void restore(Catalog catalog);

	//主題を 1 つの提供者に決めて固定する。決まらない・許していないときは理由
	std::expected<Pin, std::string> resolve(const std::string& project, const std::string& subject) const;
	//固定した宣言の機能。返した宣言は書き換わらない
	std::shared_ptr<const Action> action(const Pin& pin) const;
	std::shared_ptr<const Catalog> catalog(const std::string& decl_rev) const;
	std::shared_ptr<ProviderClient> client(const std::string& service) const;
	//今も許しているか (登録と許可を送る直前に見直す)
	bool allows(const std::string& project, const Pin& pin) const;
	bool approved_writes(const std::string& service) const;
	bool registered_writes(const std::string& service) const;

	struct ServiceView {
		std::string service;
		std::shared_ptr<const Catalog> catalog;	//まだ取れていなければ空
		std::set<std::string> subjects;
		std::string problem;	//最後の取得で採用できなかった理由
	};
	std::vector<ServiceView> services() const;

private:
	struct Known {
		ProviderEntry entry;
		std::string decl_rev;	//新しい run に使う宣言
		std::string problem;
	};
	static bool allows(const ProviderEntry& entry, const std::string& project, const std::string& subject);

	mutable std::mutex mutex_;
	std::map<std::string, Known> known_;
	std::map<std::string, std::shared_ptr<const Catalog>> catalogs_;	//declRev → 宣言
};

} // namespace concordia::ana
