// Domain: ana-engine
// サービスが公開する機能の宣言 (共通 IF 案 §3・§4)。読み取り・文法と参照の検査・ダイジェスト。
// 宣言から権限は増えない。許可との突き合わせは services/registry が行う。
#pragma once
#include "ana/contract/primitives.hpp"
#include "ana/contract/state.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace concordia::ana {

enum class FieldType : std::uint8_t { id, commit, hash, uint_, positive, boolean, time, enumeration, entity, artifact, text };
std::string_view name_of(FieldType value);

struct Field {
	FieldType type = FieldType::id;	//text は、フロー定義の texts に書いた文。値はその SHA-256 で、受け取る側 (needs) にだけ書ける
	bool required = true;
	std::vector<std::string> values;	//enum だけ
	std::optional<std::string> of;	//entity だけ
};
using Fields = std::map<std::string, Field>;

struct Touch {
	std::string of;
	std::string state;
};
struct Outcome {
	std::string name;
	Fields gives;
	std::vector<Touch> touches;
};
enum class Recovery : std::uint8_t { correct, retry, reconcile, manual };
struct Failure {
	std::string name;
	bool retryable = false;
	Effect effect = Effect::none;
	Recovery recovery = Recovery::manual;
};
struct Exec {
	bool job = false;	//mode: job / reply
	bool write = false;	//effect: write / read
	bool cooperative_cancel = false;
	std::int64_t wait_ms = 1;
	std::int64_t timeout_ms = 1;
	std::optional<std::int64_t> heartbeat_ms;
	std::int64_t retain_ms = 1;
	std::int64_t max_attempts = 1;	//初回込み
	bool launch = false;	//via: launch / relay
	bool excubitor_report = false;	//report: excubitor / self
};
struct Auth {
	bool person = false;	//actor: person / service
	std::vector<std::string> scopes;
	std::vector<std::string> resource;
	bool human_approval = false;
	std::optional<std::string> role;
};
enum class LifeState : std::uint8_t { active, deprecated, withdrawn };
struct Lifecycle {
	LifeState state = LifeState::active;
	std::optional<std::int64_t> sunset_ms;
};
struct Action {
	std::string subject;
	Version version;
	std::string summary;
	Fields needs;
	std::vector<Outcome> outcomes;
	std::vector<Failure> errors;
	std::vector<std::string> events;
	Exec exec;
	Auth auth;
	Lifecycle lifecycle;

	[[nodiscard]] const Outcome* outcome(std::string_view name) const;
	[[nodiscard]] const Failure* failure(std::string_view name) const;
};
struct EventDecl {
	std::string subject;
	Fields fields;
	std::optional<std::string> of;
};
struct Transition {
	std::string from;
	std::string on;
	std::string to;
};
struct Machine {
	std::string of;
	std::vector<std::string> states;
	std::string initial;
	std::vector<std::string> terminal;
	std::vector<Transition> transitions;
};
struct Catalog {
	Version schema;
	std::string service;
	std::int64_t revision = 1;
	std::string summary;
	std::vector<Action> answers;
	std::vector<std::string> asks;
	std::vector<EventDecl> tells;
	std::vector<std::string> hears;
	std::vector<Machine> machines;
	Json raw;
	std::string decl_rev;	//raw の決定的 CBOR の SHA-256

	[[nodiscard]] const Action* action(std::string_view subject) const;
	[[nodiscard]] const EventDecl* event(std::string_view subject) const;
	[[nodiscard]] const Machine* machine(std::string_view of) const;
};

//文法・閉包・範囲を検査して読む。知らないキー・型・必須値は宣言ごと拒む
Checked<Catalog> parse_catalog(const Json& value);
Checked<Fields> parse_fields(const Json& value, const std::string& path);

//値が宣言どおりか。余分なキーは拒む。省略できるものは欠けを保つ
std::optional<ContractError> check_values(const Fields& fields, const Json& values, const std::string& path);

//進行中の版から見て、新しい宣言が同じ Action.version のまま意味を変えていないか。変えていれば理由
std::optional<ContractError> check_same_version_same_meaning(const Catalog& before, const Catalog& after);

//サービスの code。起動定義の services[].code と完全一致で比べるので、形だけを見る
bool is_service_code(std::string_view text);

} // namespace concordia::ana
