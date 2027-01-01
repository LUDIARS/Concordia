// Domain: custom-frontend
// 個人の画面 (カスタマイズドフロントエンド) を受ける設定 (spec/feature/custom-frontend.md 第 8 章)。2 つとも書いた時だけ開く。
//   CONCORDIA_FRONT_URL    個人の画面がつなぐ公開の URL (https://名前)。Cc の画面の公開ホストとは別の名前にする
//   CONCORDIA_FRONT_PORT   同じ機械の中 (127.0.0.1) で待ち受ける port。前に置く入り口だけがここへ渡す
//   ほかに CONCORDIA_DB_PATH と、Cernere のログイン (web_sso/config.hpp) が要る
#pragma once
#include "config/env.hpp"
#include "worker_gate/wire.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>

namespace concordia::custom_frontend {

struct FrontConfig {
	worker_gate::GateUrl url;
	std::uint16_t port = 0;
};
//どちらも無ければ nullopt。片方だけ・形が違うなら理由
std::expected<std::optional<FrontConfig>, std::string> read_front_config(const config::Env& env);

} // namespace concordia::custom_frontend
