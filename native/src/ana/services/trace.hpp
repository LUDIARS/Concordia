// Domain: ana-engine
// 1 回の要求に由来する呼び出しの記録 (共通 IF 案 §9)。提供者が返した下位の呼び出しを、親子の形を確かめてから残す。
#pragma once
#include "ana/services/provider.hpp"

#include <string>
#include <vector>

namespace concordia::ana {

//Cc が出した呼び出し 1 回 (根) と、応答に入っていた下位の呼び出し
struct CallRecord {
	std::string chain;
	std::string call;
	std::string service;
	Operation operation = Operation::execute;
	std::string subject;
	std::string kick;
	bool observed = false;	//応答を受け取った
	std::string error;	//拒否の名前。無ければ空
	std::string chain_state;	//complete でなければ、観測できていない呼び出しがある
	std::vector<TraceCall> below;
};

//親子が根からつながり、ID が重ならず、件数が上限内か。違えば below を捨てて chain_state を "invalid" にする
void check_trace(CallRecord& record);
Json to_json(const CallRecord& record);

} // namespace concordia::ana
