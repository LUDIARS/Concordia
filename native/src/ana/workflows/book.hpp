// Domain: ana-engine
// @spec ワークフローの画面から本物の運営エンジンで動かす / 2. 版と登録
// 画面で作ったワークフローの版と、いま動かしてよい版。正本は運営の台帳で、版は追記だけ (書き換えない)。
//   - 名前 (グループ/名前) は表示と検索のためだけ。権限・実行先・同一性を名前から決めない。同一性は uid と版とダイジェスト
//   - 受けるのは、始め方を除いた定義の中身だけ。人が始める定義に固定し、定期・通知・公開の証跡は書けない
//   - 保存は動かすことではない。動かす版を人が選んだ (activate) ときだけエンジンに載せ、止めたら新しい run を受けない (進行中の run は固定した版で続く)
// Thread-safety: thread-safe。store と engine より先に壊すこと
#pragma once
#include "ana/engine/engine.hpp"

#include <expected>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::ana::workflows {

struct Entry {
	std::string uid;	//フローの名前になる
	std::string project;
	std::string group;
	std::string title;
	std::int64_t latest = 0;
	std::int64_t active = 0;	//0 は止まっている
	std::string active_digest;
	std::string created_by;
	std::int64_t created_at = 0;
	std::int64_t updated_at = 0;
	std::vector<std::string> names;	//今と前の名前 (揃えた形)。前の名前も、ほかのワークフローには渡さない
};
struct VersionRecord {
	std::string uid;
	std::int64_t rev = 0;
	std::string group;
	std::string title;
	Json flow;	//parse_flow に通した定義
	std::string digest;
	std::string by;
	std::int64_t at = 0;
};

struct Failure {
	std::string code;	//invalid / not-found / conflict / name-taken / unready / limit
	std::string message;
	std::vector<ContractError> errors;
};
template <class T>
using Booked = std::expected<T, Failure>;

//画面から来る版。uid が空なら新しいワークフロー
struct Draft {
	std::string project;
	std::string uid;
	std::int64_t base_rev = 0;	//編集の元にした最新の版。違えば、ほかの人が先に保存している
	std::string group;
	std::string title;
	Json body = Json::object();	//{inputs, initial, states, criteria, once?}
};

struct BookDeps {
	LedgerStore& store;
	Engine& engine;
	std::string tenant;
	std::function<std::int64_t()> now;
	std::function<std::string(std::string_view prefix)> new_id;
};

class Book {
public:
	explicit Book(BookDeps deps) : deps_(std::move(deps)) {}

	//動かしてよい版を、起動のときにエンジンへ戻す。読めない版は載せず、理由を返す
	std::vector<std::string> restore();

	std::vector<Entry> entries();
	std::optional<Entry> find(const std::string& uid);
	//新しい順
	std::vector<VersionRecord> versions(const std::string& uid);
	std::optional<VersionRecord> version(const std::string& uid, std::int64_t rev);

	//形だけを読む。宣言・許可との突き合わせは engine.check
	static Booked<FlowDefinition> compile(const Draft& draft, const std::string& uid, std::int64_t rev);
	Booked<VersionRecord> save(const Draft& draft, const std::string& by);
	//digest は人が画面で確かめた版のもの。今の宣言と許可に合わなければ unready
	Booked<Entry> activate(const std::string& uid, std::int64_t rev, const std::string& digest, const std::string& by);
	Booked<Entry> stop(const std::string& uid, const std::string& by);

private:
	void note(LedgerTx& tx, const char* kind, const Entry& entry, std::int64_t rev, const std::string& by) const;

	BookDeps deps_;
	std::mutex change_;	//台帳とエンジンの登録を、同じ順に変える
};

} // namespace concordia::ana::workflows
