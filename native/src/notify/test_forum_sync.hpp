// Domain: chat-platforms
// 審査の掲示 (Test Forum) の同期 1 回分と、その間隔の読み方 (計画の決定 45、P7i)。
// TS 版 src/discord/bot.ts の runTestForumReconcile (本社の分) と readOptionalIntEnv("CONCORDIA_DISCORD_TEST_FORUM_RECONCILE_SEC", 300, 5) の写し。
//   - open な local PR を全件読み、候補にして突き合わせる (notify/test_forum.hpp)。一覧が読めなければ投げる (呼び手が warn に書く)
//   - 終局の一覧が読めなくても同期は続ける。上流の本文は秘密や手元のパスを含みうるので、続けた事実だけを warn に書く
//   - 子会社の絞り込み (projectScope) は P9。本社は全件が範囲
// 同期を回す糸 (間隔・起動のとき・Revisor の知らせ) と閉じた投稿の一括削除の受付は main.cpp と http/test_forum_routes。
#pragma once
#include "notify/test_forum.hpp"
#include "notify/test_surfaces.hpp"
#include "pr/test_workflow.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace concordia::notify {

//discord_config の Forum の鍵 (TS 版 src/discord/config.ts の TEST_FORUM_KEY)
inline constexpr const char* kTestForumConfigKey = "test_forum_id";
inline constexpr std::int64_t kTestForumReconcileSecDefault = 300;
inline constexpr std::int64_t kTestForumReconcileSecMin = 5;
//起動から最初の同期までの遅れ。TS 版の既定 (CONCORDIA_DISCORD_BOOT_SYNC_DELAY_MS 無し) は起動のすぐ後。
//C++ 版は PR キューのチャンネルと同じく 1 秒後 (待ち受けが立つのを待つだけ)
inline constexpr std::int64_t kTestForumBootDelayMs = 1000;

//CONCORDIA_DISCORD_TEST_FORUM_RECONCILE_SEC (空・無しは 300、0 以下は定期の同期を止める、それ以外は 5 以上に切り上げ)。
//数でなければ std::invalid_argument (TS 版は既定に戻すが、C++ 版は打ち間違いで起動しない)
std::int64_t read_test_forum_reconcile_sec(const std::optional<std::string>& raw);

struct TestForumSyncDeps {
	pr::TestWorkflowSource source;
	TestSurfaceRepository* surfaces = nullptr;
	TestForumAdapter adapter;
	std::function<void(const std::string&)> info;
	std::function<void(const std::string&)> warn;
	std::function<std::int64_t()> now_ms;	//空なら shared::now_ms
};

//1 回同期する。reason は boot / periodic / notice (ログにだけ使う)
TestForumReconcileResult run_test_forum_sync(const TestForumSyncDeps& deps, const std::string& reason);

} // namespace concordia::notify
