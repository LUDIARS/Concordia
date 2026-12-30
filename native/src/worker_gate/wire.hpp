// Domain: worker-gate
// 公開の 443 でつなぐ道の、包みの形と署名 (契約 cc-worker-gate/1、spec/feature/worker-gate.md)。管制と子の両方が使う。
// TLS は入り口で終わってよい。相手の確かめは、要求と答えの 1 つずつに付ける Ed25519 の署名で行う。
//   包み = 送り手 "." 公開鍵 (base64url) "." 署名 (base64url) "." 中身 (JSON の文字列)
//   署名の対象 = 契約・向き・送り手・中身。向きが入るので、答えを要求として使えない
//   公開鍵が付いていても、信じてよい鍵かは別に確かめる。子は控えた管制の鍵と、管制は正本 (authority.hpp) の一覧と照らす
// Thread-safety: Key は作った後は変わらないので、どの糸からも使える
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

struct evp_pkey_st;

namespace concordia::worker_gate {

inline constexpr const char* kGateContract = "cc-worker-gate/1";
inline constexpr const char* kCallPath = "/worker/call";
inline constexpr const char* kSocketPath = "/worker/ws";
//WSS を開く要求に付ける、署名した包み (base64url)
inline constexpr const char* kConnectHeader = "x-concordia-worker";
//管制が送り手になるときの名前
inline constexpr const char* kControlName = "concordia";

inline constexpr std::size_t kMaxFrame = std::size_t{1024} * 1024;
inline constexpr std::int64_t kMaxSkewMs = 60'000;

enum class Direction { Ask, Answer };

//Ed25519 の秘密鍵。値は環境・記録・例外の文に出さない
class PrivateKey {
public:
	static PrivateKey generate();
	//Ed25519 でない・読めないなら nullopt
	static std::optional<PrivateKey> from_pem(const std::string& pem);
	static std::optional<PrivateKey> from_seed(std::string_view seed);
	[[nodiscard]] std::string seed() const;	//32 バイト。秘匿値
	[[nodiscard]] std::string public_key() const;	//32 バイト
	[[nodiscard]] std::string sign(std::string_view message) const;	//64 バイト

private:
	explicit PrivateKey(std::shared_ptr<evp_pkey_st> key) : key_(std::move(key)) {}
	std::shared_ptr<evp_pkey_st> key_;
};
//public_key は 32 バイト。形が違えば false
bool verify(std::string_view public_key, std::string_view message, std::string_view signature);
//Cernere の登録と同じ指紋 (SubjectPublicKeyInfo の DER の SHA-256、小文字の hex) と、登録に渡す PEM
std::string key_fingerprint(std::string_view public_key);
std::string public_key_pem(std::string_view public_key);

struct Frame {
	std::string sender;
	std::string public_key;	//32 バイト。名乗っただけの物
	std::string signature;	//64 バイト
	std::string payload;
};
std::string seal(const PrivateKey& key, Direction direction, std::string_view sender, std::string_view payload);
//形だけを見る。中身の JSON は、opens で確かめた後に読む
std::optional<Frame> parse_frame(std::string_view text);
//付いている公開鍵の持ち主が署名したか。その鍵を信じてよいかは、呼ぶ側が先に確かめる
bool opens(const Frame& frame, Direction direction);

//つなぎ先の案内 (1 行)。人が管制から子へ運ぶ。秘密は入っていない
struct Invitation {
	std::string url;	//管制の公開の URL
	std::string worker;	//子の名前 (Cernere の登録の名前)
	std::string control_key;	//管制の公開鍵 32 バイト
};
std::string encode_invitation(const Invitation& invitation);
std::optional<Invitation> parse_invitation(std::string_view text);

//https の origin (道も問い合わせも無い)。同じ機械の中 (loopback の番地) だけは http でもよい。使えなければ nullopt
struct GateUrl {
	std::string base;	//末尾の / なし
	std::string host;	//Host の値 (既定の port は付かない)
};
std::optional<GateUrl> parse_gate_url(const std::string& text);

} // namespace concordia::worker_gate
