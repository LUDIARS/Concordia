// Domain: persistence
// 保存した秘密の復号 (TS 版 secret-box.ts と同じ形式。node で暗号化した値を読む)
#include "shared/secret_box.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/test/check.hpp>

#include <filesystem>
#include <fstream>

using concordia::shared::SecretBox;
using concordia::shared::SecretBoxError;
using concordia::shared::resolve_secret_key;

namespace {

std::filesystem::path temp_file(const std::string& content) {
	const auto path = std::filesystem::temp_directory_path() / ("cc-key-" + lapilli::crypto::random_hex(6));
	std::ofstream(path, std::ios::binary) << content;
	return path;
}

} // namespace

LAPILLI_TEST("node の aes-256-gcm で作った値を復号する") {
	const SecretBox box(std::string(32, '\x09'));
	LAPILLI_CHECK_EQ(box.decrypt("enc:v1:AQEBAQEBAQEBAQEB:i6wcwnvt6igwcobZQv/7PA==:zR/qSPRAUJW+yHL817w=").value_or("?"), std::string("tok-秘密-123"));
	const auto passphrase = resolve_secret_key(std::string_view("  pass phrase \n"), "/nonexistent");
	LAPILLI_CHECK(passphrase.has_value());
	const SecretBox from_env(*passphrase);
	LAPILLI_CHECK_EQ(from_env.decrypt("enc:v1:AgICAgICAgICAgIC:WW+TdVjGsZsLsLKCoOIw7Q==:WOBd").value_or("?"), std::string("abc"));
}

LAPILLI_TEST("暗号化して戻せる。IV は毎回変わる") {
	const SecretBox box(lapilli::crypto::random_bytes(32));
	const auto a = box.encrypt("token");
	const auto b = box.encrypt("token");
	LAPILLI_CHECK(a != b);
	LAPILLI_CHECK(concordia::shared::is_encrypted(a));
	LAPILLI_CHECK_EQ(box.decrypt(a).value_or("?"), std::string("token"));
	LAPILLI_CHECK_EQ(box.decrypt(box.encrypt("")).value_or("?"), std::string(""));
}

LAPILLI_TEST("改竄・鍵違い・形の崩れは nullopt") {
	const SecretBox box(std::string(32, '\x09'));
	const SecretBox other(std::string(32, '\x08'));
	const std::string good = "enc:v1:AQEBAQEBAQEBAQEB:i6wcwnvt6igwcobZQv/7PA==:zR/qSPRAUJW+yHL817w=";
	LAPILLI_CHECK(!other.decrypt(good));
	std::string tampered = good;
	tampered[tampered.size() - 3] = tampered[tampered.size() - 3] == 'A' ? 'B' : 'A';
	LAPILLI_CHECK(!box.decrypt(tampered));
	LAPILLI_CHECK(!box.decrypt("plain"));
	LAPILLI_CHECK(!box.decrypt("enc:v1:AQEBAQEBAQEBAQEB:i6wcwnvt6igwcobZQv/7PA=="));
	LAPILLI_CHECK(!box.decrypt("enc:v1:AQEBAQEBAQEBAQEB:AAAA:zR/qSPRAUJW+yHL817w="));
	LAPILLI_CHECK(!box.decrypt("enc:v1:%%%:i6wcwnvt6igwcobZQv/7PA==:zR/qSPRAUJW+yHL817w="));
}

LAPILLI_TEST("鍵: env が先、次に鍵ファイル。どちらも無ければ nullopt。壊れた鍵ファイルは誤り。32 バイト以外の鍵は受けない") {
	const auto file = temp_file("CQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQk=\n");
	LAPILLI_CHECK(resolve_secret_key(std::nullopt, file.string()) == std::optional<std::string>(std::string(32, '\x09')));
	LAPILLI_CHECK(resolve_secret_key(std::string_view("   "), file.string()) == std::optional<std::string>(std::string(32, '\x09')));
	LAPILLI_CHECK(resolve_secret_key(std::string_view("x"), file.string()) == std::optional<std::string>(lapilli::crypto::sha256_raw("x")));
	LAPILLI_CHECK(!resolve_secret_key(std::nullopt, (file.string() + ".missing")).has_value());
	const auto bad = temp_file("c2hvcnQ=");
	bool threw = false;
	try {
		resolve_secret_key(std::nullopt, bad.string());
	} catch (const SecretBoxError&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
	threw = false;
	try {
		SecretBox box(std::string(31, 'a'));
	} catch (const SecretBoxError&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
	std::filesystem::remove(file);
	std::filesystem::remove(bad);
}
