// Domain: configuration
// 設定を置く 5 つの表 (schema_meta・discord_config・slack_config・revisor_config・github_config) の読み書き
// (TS 版 src/admin/settings-store.ts・src/config/settings/db-bindings.ts・src/db/kv-config-table.ts の写し)。
//   - 表はどれも key / value で、TS 版と同じ形。無ければ同じ形で作り、あれば列を確かめる。
//   - 書く値は全て secret-box (`enc:v1:...`) で暗号化する。平文で残る値は読めるが、読むときに暗号化し直さない (TS 版との違い。
//     C++ 版の読み取りはどこでも書かない)。
//   - 読んで書き戻す更新と、まとめた更新は 1 つの書き込みのトランザクション (BEGIN IMMEDIATE) で行う。
// Thread-safety: 接続は mutex で守る。Snapshot と Ops は作った糸だけで使う。
#pragma once
#include "settings/definition.hpp"
#include "shared/secret_box.hpp"

#include <lapilli/sqlite.hpp>

#include <array>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>

namespace concordia::settings {

inline constexpr std::array<SettingStore, 5> kSettingStores = {
	SettingStore::Meta, SettingStore::Discord, SettingStore::Slack, SettingStore::Revisor, SettingStore::Github};

//保存した値を復号できない・表の形が違う。文言に値は入れない
class ConfigTableError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

//値を読む口。空白だけの値も入っているままで返す (「未設定」とみなすかは読む側)
class ConfigReader {
public:
	virtual ~ConfigReader() = default;
	//無ければ nullopt。復号できなければ ConfigTableError
	[[nodiscard]] virtual std::optional<std::string> get(SettingStore store, const std::string& key) const = 0;
};

//トランザクションの中の口。get は DB を読む
class ConfigOps : public ConfigReader {
public:
	virtual void set(SettingStore store, const std::string& key, const std::string& value) = 0;
	virtual void remove(SettingStore store, const std::string& key) = 0;
};

class ConfigTables {
public:
	//box が無ければ読むだけ (平文の値だけ読める)。書こうとすれば ConfigTableError
	ConfigTables(lapilli::sqlite::Database db, std::optional<shared::SecretBox> box);

	//今の全ての値の写し (1 回の応答の中で同じ値を見せるため)。復号は読むときに行う。box を借りるので、この表より長く使わない
	class Snapshot final : public ConfigReader {
	public:
		[[nodiscard]] std::optional<std::string> get(SettingStore store, const std::string& key) const override;

	private:
		friend class ConfigTables;
		std::array<std::map<std::string, std::string>, kSettingStores.size()> rows_;
		const shared::SecretBox* box_ = nullptr;
	};
	[[nodiscard]] Snapshot snapshot();

	//update が投げたら何も書かない
	void transaction(const std::function<void(ConfigOps& ops)>& update);

	[[nodiscard]] bool can_encrypt() const { return box_.has_value(); }

private:
	class TransactionOps;
	std::mutex mutex_;
	lapilli::sqlite::Database db_;
	std::optional<shared::SecretBox> box_;
};

} // namespace concordia::settings
