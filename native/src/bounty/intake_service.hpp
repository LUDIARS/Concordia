// Domain: bug-bounty
// バグ報告の受付・取り下げ・追記・公開名 (TS 版 src/bounty/intake-service.ts。計画の決定 64、P9)。
// 台帳へ書いてから答える。受付では外の口を呼ばない。
// Thread-safety: thread-safe (渡された口が thread-safe なら)
#pragma once
#include "bounty/events.hpp"

namespace concordia::bounty {

struct Session {
	std::string id;
	bool active = false;
	std::optional<std::string> company_id;
	std::optional<PersonKey> requester;	//受取人
};

//報告する・直す人
struct Actor {
	std::optional<std::string> session_id;	//あればセッション。無ければ person
	PersonKey person;
};

struct Submission {
	Actor actor;
	std::string client_key;
	std::optional<std::string> project;
	std::string what_happened;
	std::string repro_steps;
	std::optional<std::string> public_name;	//空なら今のまま
	Json reply_to = Json::object();	//結果を返す受付口
	std::optional<std::string> event_id;
};

struct Receipt {
	std::string id;
	std::string status;
	std::optional<std::string> project;
	bool missing_what_happened = false;
	std::string reporter;	//公開名
	bool has_recipient = false;
	std::optional<std::pair<std::string, std::string>> event;	//ID と題名
	bool created = false;
};

struct IntakePorts {
	std::function<std::vector<Project>()> projects;
	//会社の関係プロジェクト。会社が登録に無ければ nullopt
	std::function<std::optional<std::vector<std::string>>(const std::string& company_id)> company_projects;
	std::function<std::optional<Session>(const std::string& session_id)> session;
};

//断りは BountyError
class IntakeService {
public:
	IntakeService(Store& store, IntakePorts ports) : store_(store), ports_(std::move(ports)) {}
	Receipt submit(const Submission& input);
	Receipt withdraw(const std::string& report_id, const Actor& actor);
	Receipt amend(const std::string& report_id, const Actor& actor, const std::string& what_happened, const std::string& repro_steps);
	//決めた公開名 (匿名なら nullopt)
	std::optional<std::string> set_public_name(const PersonKey& person, const std::optional<std::string>& name);
	bool is_active_session(const std::string& session_id) const;

private:
	struct Identity {
		std::string platform;
		std::optional<std::string> company_id;
		std::optional<PersonKey> person;
		std::optional<PersonKey> recipient;
		std::string session_id;
	};
	struct OwnReport {
		Json report;
		std::string actor_kind;
		std::string actor_id;
	};
	Identity identify(const Actor& actor) const;
	//本人の、まだ採否の決まっていない報告だけ
	OwnReport own_report(const std::string& report_id, const Actor& actor, const char* to, const char* wrong_state);
	Receipt receipt_of(const Json& report);
	Receipt moved(const OwnReport& own, const char* to, const Json& patch, const char* kind, std::int64_t now);

	Store& store_;
	IntakePorts ports_;
};

} // namespace concordia::bounty
