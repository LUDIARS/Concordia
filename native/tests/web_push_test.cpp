// Domain: session-message-webui
// Web Push (計画の決定 34、P6d)。TS 版 src/db/web-push-repo.test.ts の場合、RFC 8291 付録 A の値、
// 受け手の側で OpenSSL だけを使って復号する確かめ、VAPID の JWT の署名の検証、購読の口、送り手と後始末、
// 管制カードが開いたとき・催促のきっかけを試す。
#include "control_cards/reminder.hpp"
#include "control_cards/schema.hpp"
#include "http/web_push_routes.hpp"
#include "web_push/encryption.hpp"
#include "web_push/notification.hpp"
#include "web_push/p256.hpp"
#include "web_push/reminder_fanout.hpp"
#include "web_push/repository.hpp"
#include "web_push/runtime.hpp"
#include "web_push/sender.hpp"
#include "web_push/subscription_check.hpp"
#include "web_push/vapid.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>

#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/param_build.h>

#include <map>
#include <memory>
#include <vector>

using namespace concordia;
using namespace concordia::web_push;
using lapilli::Json;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using lapilli::http::ServerRequest;

namespace {

std::string b64u(std::string_view text) {
	auto out = lapilli::crypto::base64url_decode(text);
	if (!out) throw std::runtime_error("bad base64url in test");
	return *out;
}

lapilli::sqlite::Database memory_db() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return lapilli::sqlite::Database::open(":memory:", options);
}

std::unique_ptr<WebPushRepository> fresh_repo() {
	auto db = memory_db();
	ensure_web_push_schema(db);
	return std::make_unique<WebPushRepository>(std::move(db));
}

//---- 受け手の側 (OpenSSL の EVP だけで書いた、送り手と別の実装) ----

struct PkeyFree {
	void operator()(EVP_PKEY* p) const { EVP_PKEY_free(p); }
};
using Pkey = std::unique_ptr<EVP_PKEY, PkeyFree>;

struct Receiver {
	Pkey key;
	std::string public_key;	//65 バイト
	std::string auth;	//16 バイト
};

Receiver new_receiver() {
	Receiver r;
	r.key.reset(EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "P-256"));
	if (!r.key) throw std::runtime_error("keygen");
	unsigned char pub[65];
	std::size_t length = 0;
	if (EVP_PKEY_get_octet_string_param(r.key.get(), OSSL_PKEY_PARAM_PUB_KEY, pub, sizeof pub, &length) != 1 || length != 65) {
		throw std::runtime_error("pub");
	}
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で返す (§C2.5)
	r.public_key.assign(reinterpret_cast<char*>(pub), length);
	r.auth = lapilli::crypto::random_bytes(16);
	return r;
}

Pkey peer_public(std::string_view raw) {
	OSSL_PARAM_BLD* bld = OSSL_PARAM_BLD_new();
	OSSL_PARAM_BLD_push_utf8_string(bld, OSSL_PKEY_PARAM_GROUP_NAME, "prime256v1", 0);
	OSSL_PARAM_BLD_push_octet_string(bld, OSSL_PKEY_PARAM_PUB_KEY, raw.data(), raw.size());
	OSSL_PARAM* params = OSSL_PARAM_BLD_to_param(bld);
	EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_from_name(nullptr, "EC", nullptr);
	EVP_PKEY* out = nullptr;
	EVP_PKEY_fromdata_init(ctx);
	EVP_PKEY_fromdata(ctx, &out, EVP_PKEY_PUBLIC_KEY, params);
	EVP_PKEY_CTX_free(ctx);
	OSSL_PARAM_free(params);
	OSSL_PARAM_BLD_free(bld);
	if (!out) throw std::runtime_error("peer");
	return Pkey(out);
}

//RFC 5869 の HKDF (抽出と展開) を OpenSSL の EVP_KDF で
std::string hkdf(std::string_view salt, std::string_view ikm, std::string_view info, std::size_t length) {
	EVP_KDF* kdf = EVP_KDF_fetch(nullptr, "HKDF", nullptr);
	EVP_KDF_CTX* ctx = EVP_KDF_CTX_new(kdf);
	EVP_KDF_free(kdf);
	char digest[] = "SHA256";
	OSSL_PARAM params[] = {
		OSSL_PARAM_construct_utf8_string(OSSL_KDF_PARAM_DIGEST, digest, 0),
		OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SALT, const_cast<char*>(salt.data()), salt.size()),
		OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_KEY, const_cast<char*>(ikm.data()), ikm.size()),
		OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_INFO, const_cast<char*>(info.data()), info.size()),
		OSSL_PARAM_construct_end(),
	};
	std::string out(length, '\0');
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
	const int ok = EVP_KDF_derive(ctx, reinterpret_cast<unsigned char*>(out.data()), length, params);
	EVP_KDF_CTX_free(ctx);
	if (ok != 1) throw std::runtime_error("hkdf");
	return out;
}

//aes128gcm の本文を受け手の秘密鍵で開く。開けなければ nullopt
std::optional<std::string> receiver_decrypt(const Receiver& receiver, std::string_view body) {
	if (body.size() < 21) return std::nullopt;
	const std::string salt(body.substr(0, 16));
	const auto idlen = static_cast<unsigned char>(body[20]);
	if (body.size() < 21u + idlen + 16u) return std::nullopt;
	const std::string sender_public(body.substr(21, idlen));
	const std::string sealed(body.substr(21 + idlen));
	//ECDH
	Pkey peer = peer_public(sender_public);
	EVP_PKEY_CTX* dctx = EVP_PKEY_CTX_new_from_pkey(nullptr, receiver.key.get(), nullptr);
	EVP_PKEY_derive_init(dctx);
	EVP_PKEY_derive_set_peer(dctx, peer.get());
	std::string ecdh(32, '\0');
	std::size_t length = 32;
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
	const int derived = EVP_PKEY_derive(dctx, reinterpret_cast<unsigned char*>(ecdh.data()), &length);
	EVP_PKEY_CTX_free(dctx);
	if (derived != 1) return std::nullopt;
	std::string key_info("WebPush: info", 13);
	key_info.push_back('\0');
	key_info += receiver.public_key + sender_public;
	const std::string ikm = hkdf(receiver.auth, ecdh, key_info, 32);
	const std::string cek = hkdf(salt, ikm, std::string("Content-Encoding: aes128gcm\0", 28), 16);
	const std::string nonce = hkdf(salt, ikm, std::string("Content-Encoding: nonce\0", 24), 12);
	//AES-128-GCM で開く
	EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new();
	EVP_DecryptInit_ex(c, EVP_aes_128_gcm(), nullptr, nullptr, nullptr);
	EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_IVLEN, 12, nullptr);
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
	EVP_DecryptInit_ex(c, nullptr, nullptr, reinterpret_cast<const unsigned char*>(cek.data()), reinterpret_cast<const unsigned char*>(nonce.data()));
	const std::size_t ct_length = sealed.size() - 16;
	std::string plain(ct_length, '\0');
	int written = 0;
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
	EVP_DecryptUpdate(c, reinterpret_cast<unsigned char*>(plain.data()), &written, reinterpret_cast<const unsigned char*>(sealed.data()),
		static_cast<int>(ct_length));
	std::string tag = sealed.substr(ct_length);
	EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, 16, tag.data());
	int tail = 0;
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
	const int ok = EVP_DecryptFinal_ex(c, reinterpret_cast<unsigned char*>(plain.data()) + written, &tail);
	EVP_CIPHER_CTX_free(c);
	if (ok != 1) return std::nullopt;
	plain.resize(static_cast<std::size_t>(written + tail));
	//詰め物を落とし、最後の区切り 0x02 を確かめる
	while (!plain.empty() && plain.back() == '\0') plain.pop_back();
	if (plain.empty() || plain.back() != '\x02') return std::nullopt;
	plain.pop_back();
	return plain;
}

//JWS の r || s を DER にして、公開鍵 (65 バイト) で ES256 を確かめる (送り手と別の実装)
bool verify_es256(std::string_view public_key, std::string_view signing_input, std::string_view raw_signature) {
	if (raw_signature.size() != 64) return false;
	ECDSA_SIG* sig = ECDSA_SIG_new();
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
	BIGNUM* r = BN_bin2bn(reinterpret_cast<const unsigned char*>(raw_signature.data()), 32, nullptr);
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
	BIGNUM* s = BN_bin2bn(reinterpret_cast<const unsigned char*>(raw_signature.data()) + 32, 32, nullptr);
	ECDSA_SIG_set0(sig, r, s);
	unsigned char* der = nullptr;
	const int der_length = i2d_ECDSA_SIG(sig, &der);
	ECDSA_SIG_free(sig);
	Pkey key = peer_public(public_key);
	EVP_MD_CTX* md = EVP_MD_CTX_new();
	EVP_DigestVerifyInit_ex(md, nullptr, "SHA256", nullptr, nullptr, key.get(), nullptr);
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
	const int ok = EVP_DigestVerify(md, der, static_cast<std::size_t>(der_length), reinterpret_cast<const unsigned char*>(signing_input.data()),
		signing_input.size());
	EVP_MD_CTX_free(md);
	OPENSSL_free(der);
	return ok == 1;
}

std::vector<std::string> split(const std::string& text, char sep) {
	std::vector<std::string> out;
	std::size_t start = 0;
	while (true) {
		const auto at = text.find(sep, start);
		out.push_back(text.substr(start, at == std::string::npos ? std::string::npos : at - start));
		if (at == std::string::npos) return out;
		start = at + 1;
	}
}

SubscriptionInput subscription_for(const Receiver& receiver, std::string endpoint = "https://push.example.test/subscription",
	std::string client = "browser-client") {
	return SubscriptionInput{std::move(client), std::move(endpoint), lapilli::crypto::base64url_encode(receiver.public_key),
		lapilli::crypto::base64url_encode(receiver.auth)};
}

control_cards::ControlCard card(std::string id = "card-1", std::optional<std::string> owner = std::nullopt) {
	control_cards::ControlCard c;
	c.id = std::move(id);
	c.summary = "Actio のタスクを確かめてほしい";
	c.project = "actio";
	c.state = control_cards::CardState::open;
	c.remind_at = 1000;
	c.raised_at = 1;
	c.owner_user_id = std::move(owner);
	return c;
}

} // namespace

//---- 暗号化 (RFC 8291) ----

LAPILLI_TEST("RFC 8291 付録 A の値と同じ本文になる") {
	const std::string plaintext = b64u("V2hlbiBJIGdyb3cgdXAsIEkgd2FudCB0byBiZSBhIHdhdGVybWVsb24");
	const std::string as_private = b64u("yfWPiYE-n46HLnH0KqZOF1fJJU3MYrct3AELtAQ-oRw");
	const std::string as_public = b64u("BP4z9KsN6nGRTbVYI_c7VJSPQTBtkgcy27mlmlMoZIIgDll6e3vCYLocInmYWAmS6TlzAC8wEqKK6PBru3jl7A8");
	const std::string ua_public = b64u("BCVxsr7N_eNgVRqvHtD0zTZsEc6-VV-JvLexhqUzORcxaOzi6-AYWXvTBHm4bjyPjs7Vd8pZGH6SRpkNtoIAiw4");
	const std::string salt = b64u("DGv6ra1nlYgDCS1FRnbzlw");
	const std::string auth = b64u("BTBZMqHH6r4Tts7J_aSIgg");
	LAPILLI_CHECK(p256_public_from_private(as_private) == as_public);
	const std::string body = encrypt_aes128gcm(plaintext, ua_public, auth, EncryptionOverride{as_private, salt});
	LAPILLI_CHECK_EQ(lapilli::crypto::base64url_encode(body),
		std::string("DGv6ra1nlYgDCS1FRnbzlwAAEABBBP4z9KsN6nGRTbVYI_c7VJSPQTBtkgcy27mlmlMoZIIgDll6e3vCYLocInmYWAmS6TlzAC8wEqKK6PBru3jl7A_"
					"yl95bQpu6cVPTpK4Mqgkf1CXztLVBSt2Ks3oZwbuwXPXLWyouBWLVWGNWQexSgSxsj_Qulcy4a-fN"));
}

LAPILLI_TEST("受け手の側で OpenSSL だけを使って開ける (毎回の一時の鍵と salt は変わる)") {
	const auto receiver = new_receiver();
	const std::string payload = R"({"title":"管制カード","body":"見てほしい"})";
	const auto first = encrypt_aes128gcm(payload, receiver.public_key, receiver.auth);
	const auto second = encrypt_aes128gcm(payload, receiver.public_key, receiver.auth);
	LAPILLI_CHECK(first != second);
	LAPILLI_CHECK(first.substr(16, 4) == std::string("\x00\x00\x10\x00", 4));
	LAPILLI_CHECK_EQ(static_cast<int>(static_cast<unsigned char>(first[20])), 65);
	LAPILLI_CHECK(receiver_decrypt(receiver, first) == std::optional<std::string>(payload));
	LAPILLI_CHECK(receiver_decrypt(receiver, second) == std::optional<std::string>(payload));
	//別の受け手・別の auth では開けない
	const auto other = new_receiver();
	LAPILLI_CHECK(!receiver_decrypt(other, first));
	Receiver wrong_auth{Pkey(EVP_PKEY_dup(receiver.key.get())), receiver.public_key, lapilli::crypto::random_bytes(16)};
	LAPILLI_CHECK(!receiver_decrypt(wrong_auth, first));
	//空の本文・上限ちょうどの本文
	LAPILLI_CHECK(receiver_decrypt(receiver, encrypt_aes128gcm("", receiver.public_key, receiver.auth)) == std::optional<std::string>(""));
	const std::string largest(kMaxPlaintextBytes, 'x');
	const auto big = encrypt_aes128gcm(largest, receiver.public_key, receiver.auth);
	LAPILLI_CHECK_EQ(big.size(), std::size_t{4096});
	LAPILLI_CHECK(receiver_decrypt(receiver, big) == std::optional<std::string>(largest));
}

LAPILLI_TEST("暗号化: 長すぎる本文・曲線の外の点・短い auth は断る") {
	const auto receiver = new_receiver();
	bool threw = false;
	try {
		encrypt_aes128gcm(std::string(kMaxPlaintextBytes + 1, 'x'), receiver.public_key, receiver.auth);
	} catch (const EncryptionError&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
	threw = false;
	std::string off_curve = receiver.public_key;
	off_curve[64] = static_cast<char>(off_curve[64] ^ 1);
	try {
		encrypt_aes128gcm("x", off_curve, receiver.auth);
	} catch (const EncryptionError&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
	threw = false;
	try {
		encrypt_aes128gcm("x", receiver.public_key, receiver.auth.substr(0, 15));
	} catch (const EncryptionError&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
	LAPILLI_CHECK(!is_valid_p256_public(std::string(65, '\x04')));
	LAPILLI_CHECK(is_valid_p256_public(receiver.public_key));
}

//---- VAPID (RFC 8292) ----

LAPILLI_TEST("VAPID: JWT の署名を公開鍵で確かめられ、中身と Authorization の形が web-push と同じ") {
	const auto keys = generate_vapid_keys();
	const auto audience = vapid_audience("https://fcm.googleapis.com/fcm/send/abc:def?x=1");
	LAPILLI_CHECK(audience == std::optional<std::string>("https://fcm.googleapis.com"));
	const auto jwt = make_vapid_jwt(*audience, kDefaultVapidSubject, 1765700000 + kVapidExpirySeconds, keys);
	const auto parts = split(jwt, '.');
	LAPILLI_CHECK_EQ(parts.size(), std::size_t{3});
	LAPILLI_CHECK_EQ(b64u(parts[0]), std::string(R"({"typ":"JWT","alg":"ES256"})"));
	const auto claims = lapilli::json::parse(b64u(parts[1]));
	LAPILLI_CHECK_EQ(claims["aud"].get<std::string>(), std::string("https://fcm.googleapis.com"));
	LAPILLI_CHECK_EQ(claims["exp"].get<std::int64_t>(), std::int64_t{1765700000 + 43200});
	LAPILLI_CHECK_EQ(claims["sub"].get<std::string>(), std::string("mailto:concordia@localhost"));
	LAPILLI_CHECK(verify_es256(keys.public_key, parts[0] + "." + parts[1], b64u(parts[2])));
	//中身を変えたら通らない
	LAPILLI_CHECK(!verify_es256(keys.public_key, parts[0] + "." + parts[1] + "x", b64u(parts[2])));
	LAPILLI_CHECK(!verify_es256(generate_vapid_keys().public_key, parts[0] + "." + parts[1], b64u(parts[2])));
	LAPILLI_CHECK_EQ(vapid_authorization(jwt, keys), "vapid t=" + jwt + ", k=" + lapilli::crypto::base64url_encode(keys.public_key));
}

LAPILLI_TEST("VAPID: 保存の形 (base64url) から読み、組が合わない・形が違えば読まない") {
	const auto keys = generate_vapid_keys();
	const auto pub = lapilli::crypto::base64url_encode(keys.public_key);
	const auto priv = lapilli::crypto::base64url_encode(keys.private_key);
	LAPILLI_CHECK_EQ(pub.size(), std::size_t{87});
	LAPILLI_CHECK_EQ(priv.size(), std::size_t{43});
	const auto decoded = decode_vapid_keys(pub, priv);
	LAPILLI_CHECK(decoded && decoded->public_key == keys.public_key && decoded->private_key == keys.private_key);
	LAPILLI_CHECK(!decode_vapid_keys(lapilli::crypto::base64url_encode(generate_vapid_keys().public_key), priv));
	LAPILLI_CHECK(!decode_vapid_keys(pub, "short"));
	LAPILLI_CHECK(!decode_vapid_keys(pub + "=", priv));
	LAPILLI_CHECK(is_valid_vapid_subject("mailto:ops@example.com"));
	LAPILLI_CHECK(is_valid_vapid_subject("https://example.com/contact"));
	LAPILLI_CHECK(!is_valid_vapid_subject("http://example.com"));
	LAPILLI_CHECK(!is_valid_vapid_subject("mailto:"));
}

//---- 保存 (TS 版 web-push-repo.test.ts) ----

LAPILLI_TEST("保存: 届いたら連続の失敗の数を 0 に戻す (TS 版と同じ)") {
	auto repo = fresh_repo();
	const SubscriptionInput sub{"browser-client", "https://push.example.test/subscription", "public-key", "auth-key"};
	repo->upsert(sub, 1);
	repo->record_failure(sub.endpoint, 2);
	repo->record_failure(sub.endpoint, 3);
	LAPILLI_CHECK_EQ(repo->list_active().at(0).fail_count, std::int64_t{2});
	repo->record_success(sub.endpoint);
	LAPILLI_CHECK_EQ(repo->list_active().at(0).fail_count, std::int64_t{0});
}

LAPILLI_TEST("保存: 5 回続けて失敗した購読は止め、同じ endpoint を購読し直すと戻る (TS 版と同じ)") {
	auto repo = fresh_repo();
	const SubscriptionInput sub{"browser-client", "https://push.example.test/subscription", "public-key", "auth-key"};
	repo->upsert(sub, 1);
	for (int attempt = 0; attempt < 5; ++attempt) repo->record_failure(sub.endpoint, attempt + 2);
	LAPILLI_CHECK(repo->list_active().empty());
	LAPILLI_CHECK_EQ(repo->count_all(), std::size_t{1});
	repo->upsert(sub, 10);
	LAPILLI_CHECK_EQ(repo->list_active().size(), std::size_t{1});
	LAPILLI_CHECK_EQ(repo->list_active().at(0).fail_count, std::int64_t{0});
}

LAPILLI_TEST("保存: 購読した人を覚え、人の分からない購読し直し・別の人の購読・解除で外れる") {
	auto repo = fresh_repo();
	const auto r = new_receiver();
	auto input = subscription_for(r, "https://push.example.test/s", "c1");
	input.user_id = "u1";
	repo->upsert(input, 1);
	LAPILLI_CHECK_EQ(repo->list_active("u1").size(), std::size_t{1});
	LAPILLI_CHECK(repo->list_active("u2").empty());
	input.user_id = "u2";
	repo->upsert(input, 2);
	LAPILLI_CHECK(repo->list_active("u1").empty());
	LAPILLI_CHECK_EQ(repo->list_active("u2").size(), std::size_t{1});
	input.user_id.reset();
	repo->upsert(input, 3);
	LAPILLI_CHECK(repo->list_active("u2").empty());
	LAPILLI_CHECK_EQ(repo->list_active().size(), std::size_t{1});
	input.user_id = "u1";
	repo->upsert(input, 4);
	//別の client の解除では外れない
	repo->remove(input.endpoint, std::string("c2"));
	LAPILLI_CHECK_EQ(repo->list_active("u1").size(), std::size_t{1});
	repo->remove(input.endpoint, std::string("c1"));
	input.user_id.reset();
	repo->upsert(input, 5);
	LAPILLI_CHECK(repo->list_active("u1").empty());
}

LAPILLI_TEST("保存: client を付けた解除はその client の購読だけを消す") {
	auto repo = fresh_repo();
	repo->upsert(SubscriptionInput{"a", "https://push.example.test/1", "k1k1k1k1", "a1a1a1a1"}, 1);
	repo->remove("https://push.example.test/1", std::string("b"));
	LAPILLI_CHECK_EQ(repo->count_all(), std::size_t{1});
	repo->remove("https://push.example.test/1", std::string("a"));
	LAPILLI_CHECK_EQ(repo->count_all(), std::size_t{0});
}

LAPILLI_TEST("保存: TS 版が作った表をそのまま使い、列が足りなければ断る") {
	auto db = memory_db();
	//TS 版の移行 58 と同じ DDL
	db.exec("CREATE TABLE IF NOT EXISTS web_push_config (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
			"CREATE TABLE IF NOT EXISTS web_push_subscriptions (endpoint TEXT PRIMARY KEY, client_id TEXT NOT NULL, p256dh TEXT NOT NULL, "
			"auth TEXT NOT NULL, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL, fail_count INTEGER NOT NULL DEFAULT 0, disabled_at INTEGER);"
			"INSERT INTO web_push_subscriptions VALUES ('https://push.example.test/ts', 'c', 'p256dh-ts', 'auth-ts', 1, 1, 0, NULL);");
	ensure_web_push_schema(db);
	WebPushRepository repo(std::move(db));
	LAPILLI_CHECK_EQ(repo.list_active().at(0).endpoint, std::string("https://push.example.test/ts"));

	auto old = memory_db();
	old.exec("CREATE TABLE web_push_subscriptions (endpoint TEXT PRIMARY KEY, client_id TEXT NOT NULL)");
	bool threw = false;
	try {
		ensure_web_push_schema(old);
	} catch (const WebPushSchemaError&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
}

LAPILLI_TEST("保存: VAPID の鍵は無ければ作って TS 版と同じキーに書き、次からは同じものを読む") {
	auto repo = fresh_repo();
	int made = 0;
	const auto make = [&made] {
		++made;
		return std::pair<std::string, std::string>{"pub-" + std::to_string(made), "priv-" + std::to_string(made)};
	};
	const auto first = repo->load_or_create_keys(make);
	LAPILLI_CHECK(first.created);
	LAPILLI_CHECK_EQ(first.public_key, std::string("pub-1"));
	const auto second = repo->load_or_create_keys(make);
	LAPILLI_CHECK(!second.created);
	LAPILLI_CHECK_EQ(second.private_key, std::string("priv-1"));
	LAPILLI_CHECK_EQ(made, 1);
	LAPILLI_CHECK(repo->get_config("vapid_public_key") == std::optional<std::string>("pub-1"));
	LAPILLI_CHECK(repo->get_config("vapid_private_key") == std::optional<std::string>("priv-1"));
	//片方だけなら TS 版と同じく両方を作り直す
	auto half = fresh_repo();
	half->set_config("vapid_public_key", "lonely");
	LAPILLI_CHECK(half->load_or_create_keys(make).created);
}

//---- 購読の口の入力 (TS 版 api/push.ts の zod) ----

LAPILLI_TEST("購読の入力: 通る形と、押し出し先の判定 (https・公開の名前・既定のポート)") {
	const EndpointPolicy policy;
	LAPILLI_CHECK(is_allowed_endpoint("https://fcm.googleapis.com/fcm/send/abc", policy));
	LAPILLI_CHECK(is_allowed_endpoint("https://web.push.apple.com:443/QG", policy));
	LAPILLI_CHECK(is_allowed_endpoint("https://updates.push.services.mozilla.com/wpush/v2/x#", policy));
	for (const char* bad : {"http://fcm.googleapis.com/x", "https://fcm.googleapis.com:8443/x", "https://user:pw@fcm.googleapis.com/x",
			 "https://fcm.googleapis.com/x#frag", "https://localhost/x", "https://a.localhost/x", "https://printer.local/x",
			 "https://svc.internal/x", "https://nas.home.arpa/x", "https://10.0.0.1/x", "https://[::1]/x", "https://intranet/x",
			 "https://0x7f.1/x", "not a url"}) {
		LAPILLI_CHECK(!is_allowed_endpoint(bad, policy));
	}
	//試験の口は http://127.0.0.1:<port>/ の下だけ
	EndpointPolicy test;
	test.test_base = "http://127.0.0.1:12981";
	LAPILLI_CHECK(is_allowed_endpoint("http://127.0.0.1:12981/push/1", test));
	LAPILLI_CHECK(!is_allowed_endpoint("http://127.0.0.1:12981", test));
	LAPILLI_CHECK(!is_allowed_endpoint("http://127.0.0.1:12982/push/1", test));
	LAPILLI_CHECK(!is_allowed_endpoint("http://127.0.0.1:129811/push/1", test));
	LAPILLI_CHECK(is_valid_test_base("http://127.0.0.1:12981"));
	LAPILLI_CHECK(!is_valid_test_base("http://localhost:12981"));
	LAPILLI_CHECK(!is_valid_test_base("https://127.0.0.1:12981"));
	LAPILLI_CHECK(!is_valid_test_base("http://127.0.0.1:0"));
	LAPILLI_CHECK(!is_valid_test_base("http://127.0.0.1:70000"));

	const auto ok = parse_subscribe(lapilli::json::parse(R"({"client_id":"c1","subscription":{"endpoint":"https://fcm.googleapis.com/x",
		"keys":{"p256dh":"BCVxsr7N_eNgVRqvHt==","auth":"BTBZMqHH6r4Tts7J"}},"extra":1})"),
		policy);
	LAPILLI_CHECK(ok.input.has_value());
	LAPILLI_CHECK_EQ(ok.input->p256dh, std::string("BCVxsr7N_eNgVRqvHt=="));
}

LAPILLI_TEST("購読の入力: 断るときの文言は ZodError の message と同じ") {
	const EndpointPolicy policy;
	LAPILLI_CHECK_EQ(parse_subscribe(Json(nullptr), policy).error,
		std::string("[\n  {\n    \"code\": \"invalid_type\",\n    \"expected\": \"object\",\n    \"received\": \"null\",\n    \"path\": [],\n"
					"    \"message\": \"Expected object, received null\"\n  }\n]"));
	const auto missing = parse_subscribe(lapilli::json::parse(R"({"client_id":""})"), policy).error;
	LAPILLI_CHECK_EQ(missing,
		std::string("[\n  {\n    \"code\": \"too_small\",\n    \"minimum\": 1,\n    \"type\": \"string\",\n    \"inclusive\": true,\n"
					"    \"exact\": false,\n    \"message\": \"String must contain at least 1 character(s)\",\n    \"path\": [\n      \"client_id\"\n    ]\n"
					"  },\n  {\n    \"code\": \"invalid_type\",\n    \"expected\": \"object\",\n    \"received\": \"undefined\",\n    \"path\": [\n"
					"      \"subscription\"\n    ],\n    \"message\": \"Required\"\n  }\n]"));
	const auto http = parse_unsubscribe(lapilli::json::parse(R"({"client_id":"c","endpoint":"http://push.example.test/x"})"), policy).error;
	LAPILLI_CHECK_EQ(http, std::string("[\n  {\n    \"code\": \"custom\",\n    \"message\": \"subscription endpoint must be a public HTTPS origin on "
									   "the default port\",\n    \"path\": [\n      \"endpoint\"\n    ]\n  }\n]"));
	const auto junk = parse_unsubscribe(lapilli::json::parse(R"({"client_id":"c","endpoint":"nope"})"), policy).error;
	LAPILLI_CHECK(junk.find("\"validation\": \"url\",\n    \"code\": \"invalid_string\",\n    \"message\": \"Invalid url\"") != std::string::npos);
	LAPILLI_CHECK(junk.find("\"code\": \"custom\"") != std::string::npos);
	const auto keys = parse_subscribe(lapilli::json::parse(R"({"client_id":"c","subscription":{"endpoint":"https://a.example/x",
		"keys":{"p256dh":"abc","auth":"a+b/c=d=1"}}})"),
		policy).error;
	LAPILLI_CHECK(keys.find("String must contain at least 8 character(s)") != std::string::npos);
	LAPILLI_CHECK(keys.find("\"validation\": \"regex\",\n    \"code\": \"invalid_string\",\n    \"message\": \"subscription key must be base64url\",\n"
							"    \"path\": [\n      \"subscription\",\n      \"keys\",\n      \"auth\"\n    ]") != std::string::npos);
	const auto typed = parse_subscribe(lapilli::json::parse(R"({"client_id":5,"subscription":"x"})"), policy).error;
	LAPILLI_CHECK(typed.find("\"message\": \"Expected string, received number\"") != std::string::npos);
	LAPILLI_CHECK(typed.find("\"message\": \"Expected object, received string\"") != std::string::npos);
	const auto long_client = parse_unsubscribe(Json{{"client_id", std::string(129, 'c')}, {"endpoint", "https://a.example/x"}}, policy).error;
	LAPILLI_CHECK(long_client.find("String must contain at most 128 character(s)") != std::string::npos);
}

//---- 購読の口 ----

namespace {

struct RouteFixture {
	std::unique_ptr<WebPushRepository> repo = fresh_repo();
	http::WebPushRouteDeps deps;
	http::RequestContext context;

	RouteFixture() {
		deps.repo = repo.get();
		deps.public_key = "BPUBLIC";
		deps.now_seconds = [] { return std::int64_t{100}; };
	}

	lapilli::http::ServerResponse call(std::string method, std::string path, std::string body = {},
		std::vector<std::pair<std::string, std::string>> headers = {{"content-type", "application/json"}}) {
		ServerRequest r;
		r.method = std::move(method);
		r.path = path;
		r.target = std::move(path);
		r.body = std::move(body);
		for (auto& [name, value] : headers) r.headers.emplace_back(name, value);
		auto out = http::handle_web_push(deps, r, context);
		if (!out) throw std::runtime_error("not handled");
		return std::move(*out);
	}
};

const char* kSubscribeBody =
	R"({"client_id":"c1","subscription":{"endpoint":"https://push.example.test/s1","keys":{"p256dh":"BCVxsr7N_eNgVRqvHt","auth":"BTBZMqHH6r4Tts7J"}}})";

} // namespace

LAPILLI_TEST("購読の口: 公開鍵を配り、購読・解除する。他所からの書き込みと JSON でない書き込みは断る (TS 版と同じ)") {
	RouteFixture f;
	auto key = f.call("GET", "/v1/push/vapid-public-key", {}, {});
	LAPILLI_CHECK_EQ(key.status, 200);
	LAPILLI_CHECK_EQ(key.body, std::string(R"({"public_key":"BPUBLIC"})"));

	LAPILLI_CHECK_EQ(f.call("POST", "/v1/push/subscriptions", kSubscribeBody, {}).status, 415);
	LAPILLI_CHECK_EQ(f.call("POST", "/v1/push/subscriptions", kSubscribeBody, {{"content-type", "text/plain"}}).status, 415);
	auto cross = f.call("POST", "/v1/push/subscriptions", kSubscribeBody,
		{{"content-type", "application/json; charset=utf-8"}, {"sec-fetch-site", "cross-site"}});
	LAPILLI_CHECK_EQ(cross.status, 403);
	LAPILLI_CHECK_EQ(cross.body, std::string(R"({"error":"cross-origin subscription changes are forbidden"})"));
	LAPILLI_CHECK_EQ(f.repo->count_all(), std::size_t{0});

	auto ok = f.call("POST", "/v1/push/subscriptions", kSubscribeBody,
		{{"content-type", "Application/JSON; charset=utf-8"}, {"sec-fetch-site", "same-origin"}});
	LAPILLI_CHECK_EQ(ok.status, 200);
	LAPILLI_CHECK_EQ(ok.body, std::string(R"({"ok":true})"));
	LAPILLI_CHECK_EQ(f.repo->list_active().at(0).client_id, std::string("c1"));

	//入口を通った人が購読すると、その人に結び付く
	LAPILLI_CHECK(f.repo->list_active("cernere-1").empty());
	f.context.viewer.user_id = "cernere-1";
	LAPILLI_CHECK_EQ(f.call("POST", "/v1/push/subscriptions", kSubscribeBody).status, 200);
	LAPILLI_CHECK_EQ(f.repo->list_active("cernere-1").size(), std::size_t{1});
	f.context.viewer.user_id.reset();

	auto bad = f.call("POST", "/v1/push/subscriptions", "{not json");
	LAPILLI_CHECK_EQ(bad.status, 400);
	LAPILLI_CHECK(bad.body.find("Expected object, received null") != std::string::npos);

	//別の client の解除では消えない
	LAPILLI_CHECK_EQ(f.call("DELETE", "/v1/push/subscriptions", R"({"client_id":"c2","endpoint":"https://push.example.test/s1"})").status, 200);
	LAPILLI_CHECK_EQ(f.repo->count_all(), std::size_t{1});
	LAPILLI_CHECK_EQ(f.call("DELETE", "/v1/push/subscriptions", R"({"client_id":"c1","endpoint":"https://push.example.test/s1"})").status, 200);
	LAPILLI_CHECK_EQ(f.repo->count_all(), std::size_t{0});

	LAPILLI_CHECK_EQ(f.call("GET", "/v1/push/subscriptions").status, 404);
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/push/other").status, 404);
	f.deps.repo = nullptr;
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/push/vapid-public-key").status, 503);
	ServerRequest other;
	other.method = "GET";
	other.path = "/v1/pushy";
	LAPILLI_CHECK(!http::handle_web_push(f.deps, other, f.context));
}

//---- 送り手と後始末 ----

namespace {

struct SenderFixture {
	std::unique_ptr<WebPushRepository> repo = fresh_repo();
	VapidKeys keys = generate_vapid_keys();
	std::vector<ClientRequest> requests;
	std::map<std::string, int> status_for;	//endpoint → 状態コード (無ければ 201)
	EndpointPolicy policy;

	PushSender sender() {
		SenderOptions options;
		options.keys = keys;
		options.policy = policy;
		options.now_seconds = [] { return std::int64_t{1765700000}; };
		options.fetch = [this](const ClientRequest& request) {
			requests.push_back(request);
			ClientResponse response;
			const auto it = status_for.find(request.url);
			response.status = it == status_for.end() ? 201 : it->second;
			return response;
		};
		return PushSender(std::move(options));
	}
};

std::string header(const ClientRequest& request, std::string_view name) {
	for (const auto& [key, value] : request.headers) {
		if (key == name) return value;
	}
	return {};
}

} // namespace

LAPILLI_TEST("送り手: web-push と同じヘッダーで送り、本文は購読の鍵で開け、JWT は VAPID の公開鍵で確かめられる") {
	SenderFixture f;
	const auto receiver = new_receiver();
	const auto input = subscription_for(receiver);
	f.repo->upsert(input, 1);
	WebPushService service(*f.repo, f.sender(), [] { return std::int64_t{2}; }, [](const std::string&) {});
	const auto notification = card_opened_notification(card());
	LAPILLI_CHECK(notification.has_value());
	const auto report = service.notify(*notification);
	LAPILLI_CHECK_EQ(report.delivered, std::size_t{1});
	LAPILLI_CHECK_EQ(f.requests.size(), std::size_t{1});
	const auto& request = f.requests[0];
	LAPILLI_CHECK_EQ(request.method, std::string("POST"));
	LAPILLI_CHECK_EQ(request.url, input.endpoint);
	LAPILLI_CHECK_EQ(header(request, "ttl"), std::string("2419200"));
	LAPILLI_CHECK_EQ(header(request, "content-encoding"), std::string("aes128gcm"));
	LAPILLI_CHECK_EQ(header(request, "content-type"), std::string("application/octet-stream"));
	LAPILLI_CHECK(request.address_policy == lapilli::http::AddressPolicy::public_only);
	LAPILLI_CHECK(request.redirect == lapilli::http::RedirectMode::manual);
	const auto plain = receiver_decrypt(receiver, request.body);
	LAPILLI_CHECK(plain.has_value());
	const auto payload = lapilli::json::parse(*plain);
	LAPILLI_CHECK_EQ(payload["title"].get<std::string>(), std::string("管制カード (人間の判断、actio)"));
	LAPILLI_CHECK_EQ(payload["body"].get<std::string>(), std::string("Actio のタスクを確かめてほしい"));
	LAPILLI_CHECK_EQ(payload["tag"].get<std::string>(), std::string("control-card:card-1"));
	LAPILLI_CHECK_EQ(payload["cardId"].get<std::string>(), std::string("card-1"));
	LAPILLI_CHECK(!payload.contains("sessionId"));
	//Authorization: vapid t=<JWT>, k=<公開鍵>
	const auto authorization = header(request, "authorization");
	const std::string k = ", k=" + lapilli::crypto::base64url_encode(f.keys.public_key);
	LAPILLI_CHECK(authorization.rfind("vapid t=", 0) == 0);
	LAPILLI_CHECK(authorization.size() > k.size() && authorization.substr(authorization.size() - k.size()) == k);
	const auto jwt = authorization.substr(8, authorization.size() - 8 - k.size());
	const auto parts = split(jwt, '.');
	LAPILLI_CHECK(verify_es256(f.keys.public_key, parts[0] + "." + parts[1], b64u(parts[2])));
	LAPILLI_CHECK_EQ(lapilli::json::parse(b64u(parts[1]))["aud"].get<std::string>(), std::string("https://push.example.test"));
}

LAPILLI_TEST("送り手: 404 / 410 は購読を消し、他の失敗は数えて 5 回で止め、届けば数を戻す (TS 版と同じ)") {
	SenderFixture f;
	const auto a = new_receiver();
	const auto b = new_receiver();
	const auto c = new_receiver();
	f.repo->upsert(subscription_for(a, "https://push.example.test/gone410", "a"), 1);
	f.repo->upsert(subscription_for(b, "https://push.example.test/gone404", "b"), 1);
	f.repo->upsert(subscription_for(c, "https://push.example.test/flaky", "c"), 1);
	f.status_for["https://push.example.test/gone410"] = 410;
	f.status_for["https://push.example.test/gone404"] = 404;
	f.status_for["https://push.example.test/flaky"] = 500;
	std::vector<std::string> warnings;
	WebPushService service(*f.repo, f.sender(), [] { return std::int64_t{2}; }, [&warnings](const std::string& m) { warnings.push_back(m); });
	const Notification n{"t", "b", "tag", "id"};
	auto report = service.notify(n);
	LAPILLI_CHECK_EQ(report.removed, std::size_t{2});
	LAPILLI_CHECK_EQ(report.failed, std::size_t{1});
	LAPILLI_CHECK_EQ(f.repo->count_all(), std::size_t{1});
	LAPILLI_CHECK_EQ(f.repo->list_active().at(0).fail_count, std::int64_t{1});
	//ログに endpoint を出さない
	for (const auto& w : warnings) LAPILLI_CHECK(w.find("push.example.test") == std::string::npos);
	f.status_for["https://push.example.test/flaky"] = 201;
	service.notify(n);
	LAPILLI_CHECK_EQ(f.repo->list_active().at(0).fail_count, std::int64_t{0});
	f.status_for["https://push.example.test/flaky"] = 503;
	for (int i = 0; i < 5; ++i) service.notify(n);
	LAPILLI_CHECK(f.repo->list_active().empty());
}

LAPILLI_TEST("送り手: 持ち主のある知らせはその人の購読にだけ送る") {
	SenderFixture f;
	const auto a = new_receiver();
	const auto b = new_receiver();
	const auto c = new_receiver();
	auto mine = subscription_for(a, "https://push.example.test/mine", "a");
	mine.user_id = "owner-1";
	auto other = subscription_for(b, "https://push.example.test/other", "b");
	other.user_id = "owner-2";
	f.repo->upsert(mine, 1);
	f.repo->upsert(other, 1);
	f.repo->upsert(subscription_for(c, "https://push.example.test/unknown", "c"), 1);
	WebPushService service(*f.repo, f.sender(), [] { return std::int64_t{2}; }, [](const std::string&) {});
	LAPILLI_CHECK_EQ(service.notify(*card_opened_notification(card("x", std::string("owner-1")))).delivered, std::size_t{1});
	LAPILLI_CHECK_EQ(f.requests.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(f.requests[0].url, std::string("https://push.example.test/mine"));
	LAPILLI_CHECK_EQ(service.notify(*card_opened_notification(card())).delivered, std::size_t{3});
	LAPILLI_CHECK_EQ(service.notify(*card_opened_notification(card("x", std::string("nobody")))).attempted, std::size_t{0});
}

LAPILLI_TEST("送り手: 判定を通らない押し出し先・読めない鍵の行は送らずに失敗として数える") {
	SenderFixture f;
	f.repo->upsert(SubscriptionInput{"x", "http://push.example.test/plain", "BCVxsr7N_eNgVRqvHt", "BTBZMqHH6r4Tts7J"}, 1);
	f.repo->upsert(SubscriptionInput{"y", "https://push.example.test/badkeys", "not-a-point-xxxx", "BTBZMqHH6r4Tts7J"}, 1);
	WebPushService service(*f.repo, f.sender(), [] { return std::int64_t{2}; }, [](const std::string&) {});
	const auto report = service.notify(Notification{"t", "b", "tag", "id"});
	LAPILLI_CHECK_EQ(report.failed, std::size_t{2});
	LAPILLI_CHECK(f.requests.empty());
}

LAPILLI_TEST("送り手: 試験の口の押し出し先だけは loopback へつなぐ") {
	SenderFixture f;
	f.policy.test_base = "http://127.0.0.1:12981";
	const auto receiver = new_receiver();
	const auto request = f.sender().build_request(
		Subscription{"http://127.0.0.1:12981/push/1", "c", lapilli::crypto::base64url_encode(receiver.public_key),
			lapilli::crypto::base64url_encode(receiver.auth), 0},
		"{}");
	LAPILLI_CHECK(request.address_policy == lapilli::http::AddressPolicy::allow);
	LAPILLI_CHECK_EQ(lapilli::json::parse(b64u(split(header(request, "authorization").substr(8), '.')[1]))["aud"].get<std::string>(),
		std::string("http://127.0.0.1:12981"));
}

//---- 知らせの中身ときっかけ ----

LAPILLI_TEST("知らせ: 開いていないカードは送らず、持ち主のカードは宛先にその人を付ける。催促は 1 行目を題にする") {
	LAPILLI_CHECK(card_opened_notification(card("x", std::string("owner-1")))->owner_user_id == std::optional<std::string>("owner-1"));
	LAPILLI_CHECK(!card_opened_notification(card())->owner_user_id);
	auto closed = card();
	closed.state = control_cards::CardState::closed;
	LAPILLI_CHECK(!card_opened_notification(closed));
	const auto text = control_cards::render_reminder(card(), 3 * 3'600'000 + 1, 1);
	const auto reminder = card_reminder_notification(card(), text);
	LAPILLI_CHECK(reminder.has_value());
	LAPILLI_CHECK_EQ(reminder->title, std::string("⏰ 管制カードの催促 (人間の判断、3 時間経過、actio)"));
	LAPILLI_CHECK_EQ(reminder->body, std::string("Actio のタスクを確かめてほしい"));
	LAPILLI_CHECK(card_reminder_notification(card("x", std::string("owner-1")), text)->owner_user_id == std::optional<std::string>("owner-1"));
	const std::string long_summary(400, 'a');
	auto big = card();
	big.summary = long_summary;
	LAPILLI_CHECK_EQ(lapilli::text::js_length(card_opened_notification(big)->body), std::size_t{180});
}

LAPILLI_TEST("催促: Discord を点けているときは記録は Discord の結果のまま、Web Push は同じ予定に 1 回だけ") {
	int discord_calls = 0;
	bool discord_ok = false;
	std::vector<std::string> pushed;
	ReminderFanout fanout;
	fanout.discord = [&](const control_cards::ReminderInput&) -> std::optional<std::string> {
		++discord_calls;
		return discord_ok ? std::optional<std::string>("control-channel") : std::nullopt;
	};
	fanout.push = [&](const Notification& n) {
		pushed.push_back(n.card_id);
		return DeliveryReport{1, 1, 0, 0};
	};
	const auto deliver = make_reminder_delivery(std::move(fanout));
	auto c = card();
	const std::string text = "⏰ 催促\n本文";
	//Discord が失敗している間 (毎分送り直す) も Web Push は 1 回
	LAPILLI_CHECK(!deliver(control_cards::ReminderInput{c, text, std::nullopt}));
	LAPILLI_CHECK(!deliver(control_cards::ReminderInput{c, text, std::nullopt}));
	LAPILLI_CHECK_EQ(discord_calls, 2);
	LAPILLI_CHECK_EQ(pushed.size(), std::size_t{1});
	discord_ok = true;
	LAPILLI_CHECK(deliver(control_cards::ReminderInput{c, text, std::nullopt}) == std::optional<std::string>("control-channel"));
	LAPILLI_CHECK_EQ(pushed.size(), std::size_t{1});
	//次の予定 (remind_at が動いた) ではまた出す
	c.remind_at = 2000;
	deliver(control_cards::ReminderInput{c, text, std::nullopt});
	LAPILLI_CHECK_EQ(pushed.size(), std::size_t{2});
	//持ち主の付いたカードは Discord に渡さず Web Push だけに出し、その結果で記録する
	const auto before = discord_calls;
	const auto owned = card("y", std::string("owner-1"));
	LAPILLI_CHECK(deliver(control_cards::ReminderInput{owned, text, std::nullopt}) == std::optional<std::string>("web-push"));
	LAPILLI_CHECK_EQ(pushed.size(), std::size_t{3});
	LAPILLI_CHECK_EQ(discord_calls, before);
}

LAPILLI_TEST("催促: Web Push だけのときは購読があれば web-push で記録し、購読が無ければ記録しない") {
	auto repo_db = memory_db();
	control_cards::ensure_schema(repo_db);
	control_cards::ControlCardRepository cards(std::move(repo_db));
	control_cards::CardSourceItem item;
	item.source_kind = "test:push";
	item.source_key = "k";
	item.summary = "見てほしい";
	item.raised_at = 0;
	const auto opened = cards.open("card-a", item, 0);
	std::size_t subscribers = 0;
	std::size_t pushes = 0;
	ReminderFanout fanout;
	fanout.push = [&](const Notification&) {
		++pushes;
		return DeliveryReport{subscribers, 0, 0, subscribers};
	};
	const auto deliver = make_reminder_delivery(std::move(fanout));
	const std::int64_t due = opened.remind_at.value_or(0) + 1;
	std::int64_t now = due;
	control_cards::ReminderPorts ports{cards, deliver, [&now] { return now; }, [](std::int64_t) { return false; }, [](const std::string&) {}};
	LAPILLI_CHECK(control_cards::run_reminders(ports).empty());
	LAPILLI_CHECK_EQ(cards.reminder_count("card-a"), std::size_t{0});
	subscribers = 2;
	now = due + 60'000;
	LAPILLI_CHECK_EQ(control_cards::run_reminders(ports).size(), std::size_t{1});
	LAPILLI_CHECK_EQ(cards.reminder_count("card-a"), std::size_t{1});
	LAPILLI_CHECK_EQ(pushes, std::size_t{2});
	//次の予定は 24 時間後
	LAPILLI_CHECK(cards.find("card-a")->remind_at == std::optional<std::int64_t>(now + control_cards::kReminderRepeatMs));
}

LAPILLI_TEST("カードが開いた: 新しく作ったときと閉じたカードを開き直したときだけ知らせる") {
	auto db = memory_db();
	control_cards::ensure_schema(db);
	control_cards::ControlCardRepository cards(std::move(db));
	std::vector<std::string> opened;
	cards.set_opened_listener([&opened](const control_cards::ControlCard& c) { opened.push_back(c.id); });
	control_cards::CardSourceItem item;
	item.source_kind = "test:push";
	item.source_key = "k";
	item.summary = "見てほしい";
	cards.open("c1", item, 1);
	cards.open("c2", item, 2);	//開いたまま: 同じカードを返すだけ
	LAPILLI_CHECK_EQ(opened.size(), std::size_t{1});
	cards.close("c1", "resolved_at_source", 3);
	cards.open("c3", item, 4);	//開き直し
	LAPILLI_CHECK_EQ(opened.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(opened[1], std::string("c1"));
	//知らせの側が投げてもカードは作られる
	cards.set_opened_listener([](const control_cards::ControlCard&) { throw std::runtime_error("boom"); });
	item.source_key = "k2";
	LAPILLI_CHECK_EQ(cards.open("c4", item, 5).id, std::string("c4"));
}

//---- 設定 ----

LAPILLI_TEST("設定: CONCORDIA_WEB_PUSH=1 のときだけ立て、形の違う値は起動を断る") {
	std::map<std::string, std::string> values;
	const EnvLookup env = [&values](const char* name) -> std::optional<std::string> {
		const auto it = values.find(name);
		return it == values.end() ? std::nullopt : std::optional<std::string>(it->second);
	};
	LAPILLI_CHECK(!read_web_push_env(env));
	values["CONCORDIA_WEB_PUSH"] = "0";
	LAPILLI_CHECK(!read_web_push_env(env));
	values["CONCORDIA_WEB_PUSH"] = "1";
	auto config = read_web_push_env(env);
	LAPILLI_CHECK(config && config->subject == "mailto:concordia@localhost" && !config->policy.test_base);
	values["CONCORDIA_WEB_PUSH_TEST_ENDPOINT_BASE"] = "http://127.0.0.1:12981/";
	values["CONCORDIA_WEB_PUSH_SUBJECT"] = "mailto:ops@example.com";
	config = read_web_push_env(env);
	LAPILLI_CHECK(config->policy.test_base == std::optional<std::string>("http://127.0.0.1:12981"));
	LAPILLI_CHECK_EQ(config->subject, std::string("mailto:ops@example.com"));
	for (const auto& [name, value] : std::vector<std::pair<std::string, std::string>>{{"CONCORDIA_WEB_PUSH", "yes"},
			 {"CONCORDIA_WEB_PUSH_SUBJECT", "ops@example.com"}, {"CONCORDIA_WEB_PUSH_TEST_ENDPOINT_BASE", "http://10.0.0.1:80"}}) {
		auto copy = values;
		values[name] = value;
		bool threw = false;
		try {
			read_web_push_env(env);
		} catch (const WebPushConfigError&) {
			threw = true;
		}
		LAPILLI_CHECK(threw);
		values = copy;
	}
	//DB が無ければ断る
	bool threw = false;
	try {
		create_runtime(env, [](const std::string&) {}, std::nullopt, {});
	} catch (const WebPushConfigError&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
}
