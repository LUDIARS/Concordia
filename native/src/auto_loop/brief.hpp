// Domain: auto-loop
// オートループが受け手へ渡す依頼の文 (TS 版 src/bootstrap/auto-loop.ts の invoke の文を、台帳の形に合わせた物)。
// TS 版は参照だけを渡して子に読ませた。台帳の受け手は Actio を読めるとは限らないので、題名と本文も入れる (8000 字まで)。
// Thread-safety: 純関数だけ。
#pragma once
#include "federation/protocol.hpp"

#include <optional>
#include <string>

namespace concordia::auto_loop {

struct BriefInput {
	std::string project_code;
	std::string project_name;
	std::optional<std::string> repo_origin;	//手元のフォルダの場所は入れない
	std::string reference;
	std::string title;
	std::string body;
	std::optional<federation::TaskApproval> approval;
};
std::string brief(const BriefInput& input);

} // namespace concordia::auto_loop
