// Domain: execution-worker
// @implements SPEC-CC-DELEGATED-THINKING-READS
// 管制に無い物 (作業コピーの git の記録、Notion) を、管制の頼みで読む所 (spec/feature/delegated-thinking.md の「環境の PC で読む物」)。
//   - 管制の台帳に、読んでよいと決めた種類だけを聞きに行く (cc-thinking/1 の next に reads を付ける)。どの種類も決めていなければ、聞かない
//   - 管制から来るのは、何が欲しいかだけ。命令・引数・読んでよい場所は、この環境の設定とこのコードが決める
//   - 1 つずつ読む。読んだ中身も、管制の頼みの文も、ログと控えに残さない
// Thread-safety: 作る・壊すは 1 本の糸から。読むのは中の糸
#pragma once
#include "worker/config.hpp"
#include "worker/control.hpp"

#include <lapilli/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace concordia::worker {

//読めなかった。reason は符号だけ (管制の記録に残る)
class ReadFailed : public std::runtime_error {
public:
	explicit ReadFailed(const std::string& reason, bool unavailable = false) : std::runtime_error(reason), unavailable_(unavailable) {}
	[[nodiscard]] bool unavailable() const { return unavailable_; }	//この環境では、人が直すまで読めない

private:
	bool unavailable_;
};

//頼みの params から、答えの JSON を作る。読めなければ ReadFailed。stop が立ったら早く終わる
using Reader = std::function<lapilli::Json(const lapilli::Json& params, const std::atomic<bool>& stop)>;

//決めた場所の下にある作業コピーの、git の記録。{repo, since} → {log}
Reader git_log_reader(std::vector<std::string> roots);
//議論の資料と、記事 1 ページ。トークンは秘匿値
Reader notion_material_reader(std::string token, std::string api = {});
Reader notion_page_reader(std::string token, std::string api = {});
//設定にある物だけ
std::map<std::string, Reader> readers_of(const ReadPlaces& places);

class Reads {
public:
	struct Options {
		Control* control = nullptr;
		std::map<std::string, Reader> readers;	//種類 → 読み方。1 つ以上
		std::function<void(const std::string&)> log;	//種類と符号だけ
		std::chrono::milliseconds idle{3000};	//仕事が無い時に、次に聞くまで
		std::chrono::milliseconds longest{60000};	//管制が受けない時の、間の上限
	};
	explicit Reads(Options options);
	~Reads();
	Reads(const Reads&) = delete;
	Reads& operator=(const Reads&) = delete;

private:
	void work(const std::stop_token& stop);
	//仕事を 1 つ聞いて、読んで、返す。仕事が無ければ false。管制が受けなければ nullopt
	std::optional<bool> step(const std::stop_token& stop);
	std::optional<std::string> input_of(const lapilli::Json& offered, const std::string& claim, const std::stop_token& stop);	//渡された入力。続けられなければ nullopt
	lapilli::Json read(const std::string& kind, const std::string& input);
	void finish(const lapilli::Json& offered, lapilli::Json params, const std::stop_token& stop);
	std::optional<ControlAnswer> ask(const lapilli::Json& params, const std::stop_token& stop);	//管制が答えるまで、間を空けて聞き直す
	bool rest(const std::stop_token& stop, std::chrono::milliseconds time);	//止められたら false

	Options options_;
	std::string claim_;	//まだ答えの無い next の鍵。返事を失ったら同じ鍵で聞き直す
	std::string refused_;	//最後に記録した、受けてもらえない理由
	std::atomic<bool> stopping_{false};
	std::mutex mutex_;
	std::condition_variable_any wake_;
	std::jthread thread_;	//最後に作り、最初に止める
};

} // namespace concordia::worker
