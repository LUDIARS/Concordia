// Domain: ana-engine
// 登録済みの remote を読むだけの照会 (共通 IF 案 §8.5.3 の完了条件 3)。push は無い。
//   - 先端は毎回 git ls-remote で新しく取る。先端が探す commit と違うときだけ、専用の bare な置き場へ対象の ref を fetch して祖先を調べる
//     (work の clone には触れない。置き場は消してもよい写し)
//   - git はシェルを通さず argv で起動する。使える protocol を絞り、対話の入力と redirect (改名した repo への転送) を許さない
//   - Thread-safety: thread-safe (照会は 1 つずつ。待ち時間も time_limit に含む)
//   - absent は「対象の ref の履歴を全部読めて、その中に無かった」ときだけ。読めない・ref が無い・shallow で比べられないときは unknown
#pragma once
#include "ana/ledger/publication.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace concordia::ana {

//work に固定した対象と、その remote の登録された URL
struct RegisteredRemote {
	PublicationTarget target;
	std::string url;	//末尾が target.repo (owner/name) であること。値は記録にもログにも出さない (資格を含み得る)
};

struct RemoteReading {
	RemoteObservation observation;
	Json record;	//observation.proof が指す記録 (ref・両 SHA・祖先の判定)
	std::string reason;	//unknown のときの理由 (機械名)
};

struct GitRemoteOptions {
	std::filesystem::path store_dir;	//remote ごとの bare な置き場を作る所
	std::string allowed_protocols = "https:ssh";	//GIT_ALLOW_PROTOCOL の形
	std::string git = "git";
	std::function<std::int64_t()> now;	//空なら今の時刻
};

class GitRemote {
public:
	explicit GitRemote(GitRemoteOptions options);
	//commit が対象の ref に含まれるか。publication_id はこの照会の入力にした公開受領証。time_limit は全体の上限
	RemoteReading observe(const RegisteredRemote& remote, const std::string& commit, const std::string& publication_id, std::chrono::milliseconds time_limit);

private:
	GitRemoteOptions options_;
	std::timed_mutex mutex_;	//置き場への fetch を 1 つずつにする
};

} // namespace concordia::ana
