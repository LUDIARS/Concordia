// Domain: nexus-intake
// 採用した提案を組織の辞書へ書くための小さな口。提案の側は辞書の表を知らず、つなぐ側 (app/proposal_dictionary) だけが知る。
// 版は辞書が決める文字列で、同じかどうかだけを比べる。
// Thread-safety: 実装は thread-safe であること。
#pragma once
#include <optional>
#include <string>

namespace concordia::nexus {

struct DictionaryEntry {
	std::string version;
	std::string content;
};
struct DictionaryWrite {
	std::string kind;	//skill / memory / rule / inject
	std::string key;
	std::optional<std::string> base_version;	//この版のときだけ書く。nullopt は「まだ無い」
	std::string content;
	std::string proposal;	//どの提案からか (拠点 ID と提案 ID)
	std::string site_id;
	std::string actor;	//採用した人
};
struct DictionaryWriteResult {
	enum class Status { written, conflict, refused } status = Status::written;
	std::string version;	//written のときの新しい版
	std::string reason;	//refused の理由
};

class DictionaryPort {
public:
	virtual ~DictionaryPort() = default;
	//その種類を書ける辞書がつながっているか
	[[nodiscard]] virtual bool supports(const std::string& kind) const = 0;
	virtual std::optional<DictionaryEntry> current(const std::string& kind, const std::string& key) = 0;
	virtual DictionaryWriteResult write(const DictionaryWrite& change) = 0;
};

} // namespace concordia::nexus
