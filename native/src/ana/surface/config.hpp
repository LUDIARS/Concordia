// Domain: ana-engine
// 運営エンジンを Cc に組み込むときの設定。CONCORDIA_ANA=1 のときだけ読む。
//   CONCORDIA_ANA          1 で開く。0・未設定は閉じたまま。ほかの値は起動しない
//   CONCORDIA_ANA_TENANT   必須。全部の識別子に入る固定の値 (Id)
//   CONCORDIA_ANA_DB_PATH  必須。運営の台帳の SQLite。Cc 本体の DB (CONCORDIA_DB_PATH) と同じファイルは拒む
//                          (Horreum の口ができるまでの暫定。無いファイルを作るのは CONCORDIA_DB_CREATE=1 のときだけ)
//   CONCORDIA_ANA_CONFIG   任意。下の形の JSON のファイル。無ければ、誰も操作できず、フローも提供者も無い
//     { "publicHost": false,
//       "roles": [{"person": Id, "roles": [Name], "projects": [Id か "*"]}],
//       "providers": {"revisor": {"projects": [...]}, "nexus": {"projects": [...]}, "sessionRuns": {"projects": [...]},
//                     "agentTasks": {"projects": [...], "agents": ["dots"], "maxPerDay": 1〜100}},
//       "targets": [{"project", "targetId", "repoId", "repo", "remoteId", "remoteRef", "url"}],
//       "flows": ["フロー定義のファイル"],
//       "workflows": {"projects": [...]},   (書いたプロジェクトだけ、画面 /ana/workflows で作った物を登録して動かせる。無ければ画面は模擬だけ)
//                     "gates": [{"project", "policy": "決まりのファイル", "sheet": "検査に使うワークフローのファイル"}] は、実装の候補に必ず通す検査。通知は POST /v1/ana/workflows/gates で operator 本人が渡す
//       "wire": {"maxFrameBytes": 1024〜16777216, "identity": {"certificateFile", "privateKeyEnv"},
//                "listen": {"address", "port"},
//                "peers": [{"service", "host", "port", "keys": [Hash], "subjects": [Subject], "projects": [...], "durableLedger"}]} }
//   ファイルの道は、この JSON のある所から見た道。知らないキー・形の違い・資格の入った URL は理由を返す (起動しない)。
//   秘密の値は書けない。env の名前だけを書き、読んだ後に環境から消す
#pragma once
#include "ana/connect/agent_tasks.hpp"
#include "ana/contract/flow.hpp"
#include "ana/evidence/git_remote.hpp"
#include "ana/wire/registry.hpp"
#include "ana/wire/tls_setup.hpp"
#include "ana/workflows/gates.hpp"
#include "config/env.hpp"

#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::ana::surface {

struct RoleGrant {
	std::string person;	//Cernere の利用者 ID
	std::set<std::string> roles;
	std::set<std::string> projects;	//"*" は全部
};
struct PublishTarget {
	std::string project;
	RegisteredRemote remote;
};
struct WirePeer {
	std::string service;
	std::string host;
	std::uint16_t port = 0;
	std::set<std::string> keys;	//相手の公開鍵の指紋
	std::set<std::string> subjects;
	std::set<std::string> projects;
	bool durable_ledger = false;
};
struct WireListen {
	std::string address;
	std::uint16_t port = 0;
};
struct WireConfig {
	wire::Registry registry;
	wire::TlsIdentity identity;
	std::optional<WireListen> listen;	//ReportEvent の受け口
	std::vector<WirePeer> peers;
};

struct Config {
	std::string tenant;
	std::string db_path;
	bool db_create = false;
	bool public_host = false;	//Cernere の SSO を通った公開ホストの要求にも答えるか
	std::vector<RoleGrant> roles;
	std::set<std::string> revisor_projects;	//空なら使わない
	std::set<std::string> nexus_projects;
	std::set<std::string> job_projects;	//登録した仕事を頼んでよいプロジェクト
	bool unattended_jobs = false;	//登録した仕事を、段ごとの人の確認なしで起動してよいか。切なら、見えるだけで頼めない
	std::string job_owner;	//仕事の持ち主の利用者 ID。この人が始めた実行の仕事だけが動く。ソロなら Cc の持ち主なので、書かなくてよい
	std::set<std::string> task_projects;	//外のエージェントに文で頼んでよいプロジェクト
	AgentTaskRules task_rules;	//頼んでよい相手と、24 時間の回数
	bool unattended_tasks = false;	//段ごとの人の確認なしで頼んでよいか。切なら、見えるだけで頼めない
	std::string task_owner;	//この人が始めた実行からだけ頼む。ソロなら Cc の持ち主なので、書かなくてよい
	std::vector<PublishTarget> targets;
	std::vector<FlowDefinition> flows;
	bool workflow_schedules = false;	//画面で作ったワークフローを、周期で始めてよいか
	std::set<std::string> workflow_projects;	//空なら画面からの登録を開かない
	std::vector<workflows::GateRule> gates;	//実装の候補に必ず通す検査
	std::optional<WireConfig> wire;

	[[nodiscard]] bool has_role(const std::string& person, const std::string& role, const std::string& project) const;
	//そのプロジェクトに、役割が 1 つでもあるか
	[[nodiscard]] bool has_any_role(const std::string& person, const std::string& project) const;
	[[nodiscard]] const PublishTarget* target(const std::string& project, const std::string& target_id) const;
};

//env から秘密を取り出して消す口 (config::take_secret_env)
using SecretReader = std::function<std::optional<std::string>(std::string_view name)>;

//閉じていれば nullopt。守れないときは理由 (秘密と URL の値は載せない)
Checked<std::optional<Config>> read_config(const concordia::config::Env& env, const SecretReader& take_secret);

} // namespace concordia::ana::surface
