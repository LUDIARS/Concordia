// Domain: consultation
// 報告用のプライベートチャンネル (TS 版 src/platform/private-channel-request.ts・src/db/private-channels-repo.ts・
// src/discord/private-channel-provisioner.ts。計画の決定 65、P9)。受け付けて台帳に書き、Bot が指定した人だけに見えるチャンネルを作る。
//   - 同じ key は同じ行。チャンネルの ID を書いた行は作り直さない
//   - 最初の投稿を送ってから ready。失敗は failed と理由を残し、自動ではやり直さない
// Thread-safety: ReportRooms は thread-safe
#pragma once
#include "org/store.hpp"
#include "private_rooms/channel.hpp"

#include <memory>

namespace concordia::private_rooms {

void ensure_report_schema(lapilli::sqlite::Database& db);

//Discord のチャンネル名の決まりに合わせる。空になれば空
std::string normalized_channel_name(const std::string& raw);

struct ReportRequest {
	std::string error;	//空でなければ断り (invalid_name など)
	Json view;	//口の応答
	bool created = false;
};

class ReportRooms {
public:
	ReportRooms(lapilli::sqlite::Database db, org::Clock clock) : store_(std::move(db)), clock_(std::move(clock)) {}

	//body は口の本文。default_viewer は閲覧者を省いたときの管理者
	ReportRequest request(const Json& body, const std::optional<std::string>& default_viewer);
	std::optional<Json> view(const std::string& id);
	//作るのを待っている行を順に作る
	void provision_pending(const teams::Guild& guild, const CategoryMemory& category, const std::function<void(const std::string&)>& log);

private:
	void provision(const Json& row, const teams::Guild& guild, const CategoryMemory& category);
	void settle(const std::string& id, const char* status, const Json& error);

	org::Store store_;
	org::Clock clock_;
};

} // namespace concordia::private_rooms
