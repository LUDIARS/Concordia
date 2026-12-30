// Domain: persistence
// 保存した秘密の復号 (TS 版 src/shared/secret-box.ts の写し)。AES-256-GCM、形式は `enc:v1:<iv_b64>:<tag_b64>:<ct_b64>`。
// 鍵は DB の外に置く: env CONCORDIA_SECRET_KEY (任意の文字列を sha256 で 32 バイトに) か、鍵ファイル (base64 の 32 バイト)。
// C++ 版は鍵ファイルを作らない (TS 版が作った鍵を読むだけ。別の鍵で書き合うと既存の暗号文を失う)。
#pragma once
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace concordia::shared {

class SecretBoxError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

class SecretBox {
public:
	//鍵は 32 バイト。違えば SecretBoxError
	explicit SecretBox(std::string key);
	SecretBox(const SecretBox&) = delete;
	SecretBox& operator=(const SecretBox&) = delete;
	SecretBox(SecretBox&&) noexcept = default;
	SecretBox& operator=(SecretBox&&) noexcept = default;
	~SecretBox();

	std::string encrypt(std::string_view plain) const;
	//形式不正・改竄・鍵違いは nullopt
	std::optional<std::string> decrypt(std::string_view enc) const;

private:
	std::string key_;
};

bool is_encrypted(std::string_view value);

//鍵を決める。env の値 (空白だけは無いものとする) → 鍵ファイル の順。どちらも無ければ nullopt。
//鍵ファイルが 32 バイトの base64 でなければ SecretBoxError
std::optional<std::string> resolve_secret_key(std::optional<std::string_view> env_value, const std::string& key_file);

} // namespace concordia::shared
