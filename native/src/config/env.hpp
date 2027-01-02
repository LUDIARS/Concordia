// Domain: configuration
// 環境変数の読み取り口。判定はこの口越しに読み、テストでは表 (MapEnv) を渡す。
#pragma once
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::config {

class Env {
public:
	virtual ~Env() = default;
	//値が無い・空白だけなら nullopt (TS 版の `?.trim()` の扱いに揃える)
	[[nodiscard]] virtual std::optional<std::string> get(std::string_view name) const = 0;
	//入っている変数の名前 (値が空でないもの)。前置きでの検査 (組織の機能の env) に使う
	[[nodiscard]] virtual std::vector<std::string> names() const = 0;
};

//このプロセスの環境変数
class ProcessEnv final : public Env {
public:
	[[nodiscard]] std::optional<std::string> get(std::string_view name) const override;
	[[nodiscard]] std::vector<std::string> names() const override;
};

//テスト用の表
class MapEnv final : public Env {
public:
	MapEnv() = default;
	explicit MapEnv(std::map<std::string, std::string, std::less<>> values) : values_(std::move(values)) {}
	void set(std::string name, std::string value) { values_[std::move(name)] = std::move(value); }
	[[nodiscard]] std::optional<std::string> get(std::string_view name) const override;
	[[nodiscard]] std::vector<std::string> names() const override;
private:
	std::map<std::string, std::string, std::less<>> values_;
};

//書く側の機能の旗。"1" なら true、"0"・未設定なら false。それ以外は std::invalid_argument (起動しない)
bool read_switch(const Env& env, std::string_view name);

//読むだけの機能の旗 (項目11)。未設定・"1" なら true、"0" なら false。それ以外は std::invalid_argument。
//前提 (DB 等) が無いときの扱いは呼ぶ側が決める: 明示 "1" は前提不足で起動を止め、未設定は静かに切る。
bool read_switch_default_on(const Env& env, std::string_view name);

//前後の空白を落とす
std::string trim(std::string_view text);

//秘密の値を取り出してから、このプロセスの環境から消す (hub-status §5「起動時に env から取り出して消す」)
std::optional<std::string> take_secret_env(std::string_view name);

} // namespace concordia::config
