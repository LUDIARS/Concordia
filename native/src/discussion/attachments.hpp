// Domain: team-discussion-conversation
// 議論の投稿の添付を取り直す (TS 版 src/discord/{team-attachment-reader,team-attachment-fetcher,image-inbox,attachment-inbox}.ts と
// src/team-discussion-conversation/discord-evaluation-images.ts。計画の決定 71、P9-11)。
//   - 取りに行くのは Discord の CDN だけ。転送はたどらない。大きさと件数に上限がある
//   - 画像の形式は中身の先頭で決める (申告の種類は信じない)
//   - まとめに渡す画像はメモリの中だけで扱う。口 (/v1/teams/:id/discussion/…/attachments) の分は一時フォルダへ保存し、7 日で消す
// Thread-safety: thread-safe (状態はファイルだけ)
#pragma once
#include "discussion/evidence.hpp"
#include "teams/guild.hpp"

#include <lapilli/http/client.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::discussion {

//人に見せる理由を持つ失敗
class InboxError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

using Fetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;

struct AttachmentDeps {
	std::shared_ptr<const teams::Guild> guild;
	Fetch fetch;	//CDN から読む
	std::filesystem::path inbox_root;	//空なら OS の一時フォルダ
	const std::atomic<bool>* cancel = nullptr;
	std::function<void(const std::string&)> warn;
	std::function<std::string()> new_uuid;
};

bool is_discord_cdn(const std::string& url);
//image/png・image/jpeg・image/gif・image/webp。ほかは空
std::string image_type_of(std::string_view bytes);
//保存に使うファイル名。パス・制御文字・Windows で使えない字と名前を避ける
std::string safe_file_name(const std::string& name);

//まとめに渡す画像。読めなかった物は理由
std::map<std::string, ImageRead> read_images(const AttachmentDeps& deps, const Scope& scope, const std::string& message_id, const std::vector<std::string>& ids,
	std::chrono::milliseconds timeout = std::chrono::seconds(25));

struct AttachmentsResult {
	std::string error;	//空なら成功。discord_api_error・store_failed
	std::string detail;
	Json attachments = Json::array();	//{kind, name, size, path, url}
};
AttachmentsResult store_attachments(const AttachmentDeps& deps, const std::string& team_id, const std::string& channel_id, const std::string& message_id);

} // namespace concordia::discussion
