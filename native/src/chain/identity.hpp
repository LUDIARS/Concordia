// Domain: service-chain
// 自分の証明書を、起動のたびに秘密鍵から作る。相手は公開鍵の指紋だけを見るので、証明書を配らず、期限切れで止まることも無い。
#pragma once
#include <celeritas/identity.hpp>

#include <optional>
#include <string>

namespace concordia::chain {

//秘密鍵 (PEM) を読めなければ nullopt。common_name は表示用 (相手は見ない)
std::optional<celeritas::Identity> make_identity(const std::string& private_key_pem, const std::string& common_name);

} // namespace concordia::chain
