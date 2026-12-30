// Domain: execution-worker
// 同じ PC の Nexus (起動役) と Excubitor (ランナー) の頼みに答える所 (spec/feature/execution-worker.md 第 2・3 章)。
// 頼み {contract, call, …} 1 つに、{status, body} を 1 つ返す。status と body は、管制の台帳の口と同じ番号と本文。
//   reserved・launch・receipt   site と token (拠点の名乗り) と body
//   claim                       body。この環境の交換用の資格は、ここで付ける
//   report・finish              proof (ランナーが持つ鍵) と body。finish は、実行権を聞いた時の乱数でもよい (鍵を失った取り次ぎ役のため)
//   declare                     body。Nexus が、使えるモデルの一覧を期限付きで申告する (capabilities.hpp)
//   harness                     body。開発ツールの判定の記録を管制へ取り次ぐ (harness_events/batch.hpp)。ここでは控えない
//   think                       body。考える仕事を取り次ぐ (delegated-thinking)。読まない・控えない・送り直さない
//   loop                        body。オートループの頼み (cc-loop/1) を取り次ぐ。think と同じ
//   status                      このワーカーの様子
// 起動と実行権は、管制に聞く前に意図を残す。残せなければ聞かない。動いたか分からない試行には、二度と許しを出さない。
// Thread-safety: thread-safe
#pragma once
#include "worker/capabilities.hpp"
#include "worker/control.hpp"
#include "worker/store.hpp"

#include <lapilli/json.hpp>

#include <functional>
#include <map>
#include <string>

namespace concordia::worker {

inline constexpr const char* kDoorContract = "cc-worker-door/1";

class Desk {
public:
	struct Options {
		Control* control = nullptr;
		Store* store = nullptr;
		Capabilities* capabilities = nullptr;
		std::string exchange_credential;	//秘匿値。だれにも返さない
		std::map<std::string, std::string> target_credentials;	//起動先ごとの資格 (秘匿値)。ここに無い起動先には上の物を使う
		std::string worker;
		std::string version;
		std::function<void(const std::string&)> log;	//番号も中身も渡さない
	};
	explicit Desk(Options options) : options_(std::move(options)) {}

	ControlAnswer answer(const lapilli::Json& ask);
	//預かった結果を管制へ届ける。残りがあり、管制に届かなければ false
	bool deliver();
	[[nodiscard]] lapilli::Json status();

private:
	ControlAnswer launch(const std::string& site, const std::string& token, const std::string& body);
	void keep_receipt(const std::string& body) const;
	ControlAnswer claim(const std::string& body);
	ControlAnswer report(const std::string& key, const std::string& body);
	ControlAnswer finish(const std::string& key, const std::string& body);
	ControlAnswer harness(const std::string& body) const;

	Options options_;
};

} // namespace concordia::worker
