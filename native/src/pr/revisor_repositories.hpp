// Domain: revisor-local-pr
// Revisor の登録 (リポジトリと登録テスト) の読み書き (TS 版 src/pr/revisor-repository-client.ts・revisor-repository-snapshot.ts・
// src/api/project-revisor-record.ts の写し。計画の決定 54)。
// Revisor の登録の口は全項目の upsert なので、読んだ登録の 1 か所だけを変えて送り返す。workflow を送らなければ Revisor の今の値が残る。
// token はログにも例外の文にも出さない。
#pragma once
#include "pr/revisor.hpp"
#include "projects/registry.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace concordia::pr {

struct RepositoryTestCase {
	std::string name;
	std::string command;
	std::vector<std::string> args;
	std::string cwd;
	lapilli::Json timeout_ms;	//数 (Revisor の値のまま)
	std::optional<std::vector<std::string>> kinds;
	bool runtime = false;
	bool always = false;
	//Revisor の登録の口と管理の口の形 (snake_case)
	[[nodiscard]] lapilli::Json json() const;
};

struct RepositoryRecord {
	std::string repository;
	std::string root_path;
	std::string base_ref;
	std::optional<std::string> workflow;	//revisor か github
	std::vector<RepositoryTestCase> test_cases;
};

//1 件でも読めない行があれば throw (読めない登録を「登録が無い」にしない)
std::vector<RepositoryRecord> parse_repository_records(const lapilli::Json& body);
//登録の本文。workflow は渡したときだけ足す
lapilli::Json registration_body(const RepositoryRecord& record, const std::vector<RepositoryTestCase>& test_cases,
	const std::optional<std::string>& workflow = std::nullopt);
//repo_origin (owner/name) → 作業場所の順で引く
const RepositoryRecord* find_repository_record(const std::vector<RepositoryRecord>& records, const projects::ProjectCodeRow& row);

//登録の読み書き。失敗は throw。テストは関数を差し替える
struct RepositoryAdmin {
	std::function<std::vector<RepositoryRecord>()> list;
	std::function<void(const RepositoryRecord&, const std::string& workflow)> set_workflow;
	std::function<void(const RepositoryRecord&, const std::vector<RepositoryTestCase>&)> set_test_cases;
};

struct RepositoryClientOptions {
	std::function<int()> resolve_port;	//解決できなければ throw
	std::function<std::string()> token;	//要求ごとに読む。空なら書けない
	RevisorFetch fetch;	//空なら lapilli::http::fetch
	std::function<std::int64_t()> now;
	std::int64_t timeout_ms = 10000;	//ポートの照会と Revisor との往復を合わせた上限
};

RepositoryAdmin repository_client(RepositoryClientOptions options);

//表示に使う登録の一覧の写し。古くなれば裏で 1 本だけ取り直し、待たせるのは最初の 1 回の短い間だけ。
//push の可否のような判定には使わない (古い値で誤る)。
//Thread-safety: 全ての操作を中の mutex で守る。裏の取得は状態を共有して持つので、この物が先に消えても安全
class RepositorySnapshot {
public:
	struct Options {
		std::function<std::vector<RepositoryRecord>()> list;
		std::function<bool(std::function<void()>)> post;	//裏の列に積む (積めなければ false)
		std::function<std::int64_t()> now;
		std::int64_t fresh_ms = 30000;	//これより新しければ取り直さない
		std::int64_t max_stale_ms = 5 * 60000;	//これより古い写しは使わない (分からない)
		std::int64_t cold_wait_ms = 50;	//写しが無いときに待つ上限
	};
	explicit RepositorySnapshot(Options options);
	//nullopt は「Revisor の状態が分からない」
	std::optional<std::vector<RepositoryRecord>> read();
	//書いた後に写しを捨てる (その前に出た取得の結果も使わない)
	void invalidate();

private:
	struct State;
	void refresh_locked(const std::shared_ptr<State>& state);
	Options options_;
	std::shared_ptr<State> state_;
};

} // namespace concordia::pr
