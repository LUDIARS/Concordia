// Domain: service-chain
// サービス間の通信の最初の試し: 試し用の Cernere と Memoria に、Concordia の頼む部品だけでつなぎ、6 つの確かめを 1 つずつ行って合否を出す。
// Concordia の本体は動かさない。手順と設定の形: spec/feature/service-link-trial.md。
#pragma once
#include "chain/link_config.hpp"
#include "chain/memoria_link.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::link_trial {

//かける時間。試験だけが縮める
struct Pace {
	std::chrono::milliseconds poll{500};
	std::chrono::milliseconds session{30'000};	//Cernere とのセッションが開くまで
	std::chrono::milliseconds revoke{15'000};	//組を取り消してから、読めなくなるまで
	std::chrono::milliseconds change{120'000};	//人の操作 (組を戻す、Cernere を止める・始める) が届くまで
	std::chrono::milliseconds hold{std::chrono::minutes(20)};	//続けて読む長さ。資格の期限 (15 分) を越える
	std::chrono::milliseconds hold_poll{10'000};
};

struct Settings {
	chain::LinkConfig link;	//秘密鍵と client secret を含む。画面にも記録にも出さない
	std::string memoria_url;	//試し用の Memoria の HTTP の口。用意と確かめだけに使う
	std::filesystem::path memoria_log;
	std::vector<std::uint16_t> ports;	//試しで使う port。始める前に空いているかを見る
	std::vector<std::filesystem::path> folders;	//試しで作るフォルダ。同じく、まだ無いか空かを見る
	Pace pace;
};

enum class Reading {
	all,
	places,	//port とフォルダだけ。鍵も登録もまだ無いときの点検に使う
};
//設定のファイル (JSON)。守れないときは理由 (秘密の値も、鍵の中身も載せない)
std::expected<Settings, std::string> read_settings(const std::filesystem::path& file, Reading reading = Reading::all);

struct Ports {
	std::function<void(const std::string& line)> say;
	//人にしてほしいことを出して、終わったと答えるまで待つ。答えが来なければ false
	std::function<bool(const std::string& what)> ask;
	chain::HttpFetch http;
};

//何も始める前と、片付けた後の点検: 試しで使う port を誰も使っていないか、フォルダが無いか空か。合わない物の説明 (空なら合格)
std::vector<std::string> overlaps(const Settings& settings, const chain::HttpFetch& http);

//step は 1〜6。空なら順に全部 (落ちても次へ進む)。全部合格なら true。link の始めに失敗したら投げる (std::runtime_error)
bool run(const Settings& settings, const Ports& ports, const std::vector<int>& steps);

} // namespace concordia::link_trial
