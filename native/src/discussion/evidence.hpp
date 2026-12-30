// Domain: team-discussion-conversation
// まとめに渡す資料の用意 (TS 版 src/team-discussion-conversation/{evidence-policy,evaluation-evidence}.ts。計画の決定 71、P9-11)。
// 投稿の中のリンクと添付を、件数の上限の中で確かめる。読めなかった物は理由を付けて「未確認」にする。
// Thread-safety: 関数だけ
#pragma once
#include "discussion/policy.hpp"
#include "thinking/desk.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace concordia::discussion {

inline constexpr int kMaxLinks = 5;
inline constexpr int kMaxImages = 4;
inline constexpr std::size_t kMaxImageBytes = 3u << 20;

struct Scope {
	std::string team_id;
	std::string channel_id;
	std::string surface_id;
};

struct StoredPost {
	std::string id;
	std::string content;
	std::string attachments_json;
};

//読めたら text は本文、読めなければ理由
struct LinkRead {
	bool read = false;
	std::string text;
	bool operator==(const LinkRead&) const = default;
};
//画像か、読めなかった理由
using ImageRead = std::variant<thinking::Image, std::string>;

struct LinkTarget {
	std::string url;	//見せる形 (問い合わせの部分を落とした物)
	std::optional<std::string> target;	//取りに行く先。無ければ取りに行けない URL
};
std::vector<LinkTarget> links_in(const std::string& content);

struct AttachmentMeta {
	std::string id;
	std::string name;
	double size = 0;
	bool image = false;
};
//記録が壊れていれば nullopt
std::optional<std::vector<AttachmentMeta>> recorded_attachments(const std::string& json);

struct EvidencePorts {
	std::function<LinkRead(const std::string& target)> read_link;
	std::function<std::map<std::string, ImageRead>(const Scope& scope, const std::string& post_id, const std::vector<std::string>& ids)> read_images;
	std::function<std::optional<LinkRead>(const std::string& team_id, const std::string& post_id, const std::string& target)> cached_link;
	//先に入っていた物があれば、それを返す
	std::function<LinkRead(const std::string& team_id, const std::string& post_id, const std::string& target, const LinkRead& value)> save_link;
};

struct Evidence {
	Json posts = Json::array();
	std::vector<thinking::Image> images;
};
//active が偽になったら (停止・所有が外れた) 投げる
Evidence prepare_evidence(const Scope& scope, const std::vector<StoredPost>& posts, const EvidencePorts& ports, const std::function<bool()>& active);

} // namespace concordia::discussion
