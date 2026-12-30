// Domain: observability
// サービスの起動・停止・再起動を、途中で Concordia が再起動しても続けられる「仕事」として頼む口。
// 実装は chain/service_operations (サービス間の通信)。通信を開いていなければ渡されず、呼ぶ側は今の HTTP の口 (client.hpp) を使う。
//   1. open で仕事を控える (何を、何のために。続けるのに要る値を input に入れる)
//   2. operate で段ごとに頼んで待つ。同じ仕事の同じ段をもう一度呼ぶと、二度頼まずに、前の結論か続きを返す
//   3. 全部終わったら close。stopped が返ったら close しないで抜ける (次の起動で pending から続ける)
#pragma once
#include "excubitor/client.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace concordia::excubitor {

//仕事の種類。始まり方 (AIFormat の origin) と、続きを行う部品がこれで決まる
inline constexpr const char* kConfirmStartWork = "confirm-start";
inline constexpr const char* kConfirmOkWork = "confirm-ok";
inline constexpr const char* kConfirmNgWork = "confirm-ng";
inline constexpr const char* kExRunWork = "ex-run";
inline constexpr const char* kExRebootWork = "ex-reboot";
inline constexpr const char* kCheckoutDeployWork = "checkout-deploy";

enum class WorkEnd : std::uint8_t {
	succeeded,	//起動と再起動は、死活の確かめまで通った
	failed,	//できなかったと確かめた
	not_started,	//何も始まっていない (断られた、届かなかった)
	unknown,	//結果が分からない。対象を確かめる
	stopped,	//Concordia が止まる途中。次の起動で続ける
};

struct WorkResult {
	WorkEnd end = WorkEnd::unknown;
	std::string outcome;	//started | restarted | stopped | unchanged (成功だけ)
	std::string reason;	//成功でないときの、人が読む理由
	std::optional<bool> running;	//終わった時点で動いているか (Excubitor が答えたときだけ)
};

struct WorkStep {
	std::string step;	//仕事の中で重ならない段の名前 (小文字の英数字と -、48 文字まで)
	std::string code;	//サービスコード
	ServiceAction action = ServiceAction::start;
	bool built = false;	//Concordia が、この checkout をもうビルドした (二度目をさせない)
};

struct Work {
	std::string id;
	std::string kind;
	lapilli::Json input = lapilli::Json::object();
	bool touched = false;	//どれかの段を頼んだことがある
};

//Thread-safety: thread-safe (同じ仕事の同じ段を同時に呼ばない)
class ServiceWork {
public:
	virtual ~ServiceWork() = default;
	//仕事を控え、番号を返す
	virtual std::string open(const std::string& kind, const lapilli::Json& input) = 0;
	//呼んだ糸で終わりまで待つ (長いときは 40 分を超える)
	virtual WorkResult operate(const std::string& work, const WorkStep& step) = 0;
	virtual void close(const std::string& work) = 0;
	//終わっていない仕事 (古い順)
	virtual std::vector<Work> pending() = 0;
};

inline constexpr const char* kWorkStoppedText = "Concordia を止めています。起動し直した後に続け、結果を知らせます";

} // namespace concordia::excubitor
