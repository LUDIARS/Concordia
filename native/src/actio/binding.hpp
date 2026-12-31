// Domain: taskflow
// Actio の紐付け (どのリポジトリ・プロジェクトを、どの Actio のプロジェクト・持ち主・チームとして読むか)。
// TS 版 src/taskflow/actio-binding.ts・actio-binding-scope.ts・actio-project-binding.ts・actio-projects.ts・
// actio-projects-cache.ts・actio-team-selection.ts の写し。
//   - 明示の紐付けは CONCORDIA_ACTIO_TASK_BINDINGS (JSON)。無ければ EXCUBITOR_SERVICE_CONFIG_JSON の actioTaskBindings
//     (Excubitor が起動時に渡す)。どちらも無ければ 0 件 (登録からの発見だけ)。形が違えば TS 版と同じ文で失敗する
//   - トークンは設定に値を書かず、tokenEnv に env の名前だけを書く (値は要求のたびに env から読む)
//   - 発見: Cc の登録 (project_codes の code・project・repo_path) と Actio の登録 (GET /api/projects/cc の code) を
//     code の完全一致で結ぶ。明示の紐付けが同じリポジトリにあればそちらが勝つ。登録が複数のチームなら team を決めず候補を持つ
//   - 明示の紐付けが bearer だけなら発見はしない (bearer の配置を loopback に変えない)
//   - authMode "service" (C++ 版だけ): 公開モードの Actio を、Concordia というサービス自身として、足されたチームのタスクだけ読む。
//     ownerId は "service:concordia"、teamId は必須で、tokenEnv と subsidiaryId は書けない。書き込みはできない。
//     公開モードの Actio はサービスにプロジェクトの登録を見せないので、これだけの設定でも発見はしない (紐付けは全部ここに書く)
// TS 版との違い: プロジェクト名の大小を無視した比べ方は ASCII だけ (計画の決定 14)。Windows のパスを小文字にするのも
// ASCII だけ。win32 のパスの正規化は repositoryKey が使う絶対パス (ドライブ・UNC) の分だけを写した。
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::actio {

//公開モードの Actio での Concordia の名前 (Cernere に登録したサービス名に service: を付けたもの)
inline constexpr const char* kServiceOwner = "service:concordia";

struct Binding {
	std::string repo_path;
	std::string project;
	std::string project_id;
	std::string owner_id;
	std::optional<std::string> auth_mode;	//"bearer" | "loopback" | "service" (無ければ bearer 扱い)
	std::optional<std::string> token_env;	//env の名前だけ
	std::optional<std::string> subsidiary_id;
	std::optional<std::string> team_id;
	//発見で、登録が複数のチームのときだけ持つ (team_id は null のまま)
	std::optional<std::vector<std::string>> team_candidates;

	[[nodiscard]] bool local() const { return auth_mode && *auth_mode == "loopback"; }
	[[nodiscard]] bool service() const { return auth_mode && *auth_mode == "service"; }
	bool operator==(const Binding&) const = default;
};

//ローカルの持ち主 (TS 版 LOCAL_ACTIO_ACCESS)。repo_path・project・project_id は空
Binding local_access();

//TS 版と同じ鍵の名前の JSON (無い鍵は出さない。テストと突き合わせ用)
lapilli::Json binding_json(const Binding& binding);

//env の生の値 (空文字も「ある」として返す。TS 版の `!== undefined` と同じ)
using RawEnv = std::function<std::optional<std::string>(const char* name)>;

//TS 版 readActioBindings。失敗は ActioError (TS 版と同じ文。値は載せない)
std::vector<Binding> read_bindings(const RawEnv& env);

//TS 版 repositoryKey (Windows の絶対パスは大小を畳み、区切りを / に、末尾の / を落とす)
std::string repository_key(const std::string& value);
//node の path.posix.isAbsolute || path.win32.isAbsolute
bool is_absolute_path(const std::string& value);

struct BindingScope {
	enum class Kind { Project, RepoPath };
	Kind kind = Kind::Project;
	std::string value;
	static BindingScope project(std::string name) { return {Kind::Project, std::move(name)}; }
	static BindingScope repo_path(std::string path) { return {Kind::RepoPath, std::move(path)}; }
};

//TS 版 matchesActioBindingScope
bool matches_scope(const std::string& project, const std::string& repo_path, const std::optional<BindingScope>& scope);

struct RepositoryProject {
	std::string code;
	std::string project;
	std::string repo_path;
};

struct ActioProject {
	std::string code;
	std::string name;
	std::vector<std::string> team_ids;
};

//GET /api/projects/cc の本体 (TS 版 listLocalActioProjects の検査)。形が違えば "Invalid Actio project list response"、
//code が重なれば "Actio project registration is ambiguous"
std::vector<ActioProject> parse_actio_projects(const lapilli::Json& body);

//TS 版 mergeActioProjectBindings
std::vector<Binding> merge_project_bindings(const std::vector<Binding>& configured, const std::vector<RepositoryProject>& repositories,
	const std::vector<ActioProject>& registered, const std::optional<BindingScope>& scope);

//TS 版 createActioBindingReader: 要求のたびに読む (登録を足しても Cc を起こし直さなくてよい)
class BindingReader {
public:
	BindingReader(std::vector<Binding> configured, std::function<std::vector<RepositoryProject>()> repositories,
		std::function<std::vector<ActioProject>()> registered);
	std::vector<Binding> operator()(const std::optional<BindingScope>& scope = std::nullopt) const;
	[[nodiscard]] const std::vector<Binding>& configured() const noexcept { return configured_; }

private:
	std::vector<Binding> configured_;
	std::function<std::vector<RepositoryProject>()> repositories_;
	std::function<std::vector<ActioProject>()> registered_;
};

//TS 版 cachedActioProjects: 30 秒は同じ一覧を使い回す。同時の読み手は 1 回の取得を待ち合わせる。失敗は覚えない
inline constexpr std::int64_t kProjectsCacheTtlMs = 30'000;

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: load と now は鍵の中で呼ぶので、そこから呼び返さない
class CachedProjects {
public:
	CachedProjects(std::function<std::vector<ActioProject>()> load, std::function<std::int64_t()> now,
		std::int64_t ttl_ms = kProjectsCacheTtlMs);
	std::vector<ActioProject> operator()();

private:
	std::function<std::vector<ActioProject>()> load_;
	std::function<std::int64_t()> now_;
	std::int64_t ttl_ms_;
	std::mutex mutex_;
	std::optional<std::vector<ActioProject>> cached_;
	std::int64_t cached_at_ = 0;
};

//チームの選び方 (TS 版 actio-team-selection.ts)
class TeamSelectionError : public std::runtime_error {
public:
	explicit TeamSelectionError(std::vector<std::string> candidates);
	[[nodiscard]] const std::vector<std::string>& candidates() const noexcept { return candidates_; }

private:
	std::vector<std::string> candidates_;
};

std::vector<std::string> binding_team_candidates(const Binding& binding);
//頼まれた登録済みのチームだけを使う。頼まれなければそのまま
Binding select_team(const Binding& binding, const std::optional<std::string>& requested);
//サービスとして読むときは、紐付けのチームのタスクだけ (チームの無いタスクも外)
bool task_team_in_scope(const Binding& binding, const std::optional<std::string>& task_team);
//サービスとして読むタスクの持ち主はチームの人なので、持ち主では絞らない (見える範囲は Actio がチームで決める)
bool task_owner_in_scope(const Binding& binding, const std::optional<std::string>& task_owner);
//チームの無いタスクへ書き込むチーム (無ければ nullopt)
std::optional<std::string> late_bound_team(const Binding& binding, const std::optional<std::string>& task_team);

} // namespace concordia::actio
