// project code の登録簿の読み口の形 (TS 版 src/api/project-codes.ts の GET・src/api/project-code-origin.ts・
// src/api/project-notification-preferences.ts の toNotificationPreferenceView・src/deploy/notification-target-policy.ts の
// parseNotificationPolicy・src/api/project-revisor-record.ts の ownerRepoFromOrigin・src/discord/project-code-view.ts の写し)。
// JSON の鍵の順も TS 版と同じにする (TS 版と C++ 版の応答を文字列のまま突き合わせる)。
//   - 管理の一覧 (admin) のチーム・関係会社の欄は、組織の機能を移す P9 まで空。Revisor の登録との照合 (revisor の欄と
//     revisor_workflow の写しの直し) は P7e まで行わず、TS 版で Revisor に問い合わせられなかったときと同じ形 (revisor: null、
//     revisor_available: false、revisor_workflow は保存値) で返す
#pragma once
#include "projects/registry.hpp"

#include <lapilli/json.hpp>

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::projects {

//`https://github.com/OWNER/NAME(.git)` / `git@github.com:OWNER/NAME.git` → `OWNER/NAME` (前後の空白は落として読む)。
//それ以外は nullopt
std::optional<std::string> owner_repo_from_origin(std::string_view origin);

//TS 版 CODE_PATTERN (^[A-Za-z][A-Za-z0-9-]{0,31}$)
bool is_project_code_syntax(std::string_view code);

//deploy_notify の保存値 → kind が discord / slack / cc-channel で target が文字列の項目だけ (項目はそのまま返す)。
//読めなければ []
lapilli::Json deploy_notify_json(const std::string& raw);

//通知の設定の表示形 { configured, enabled, hq, subsidiary_scope, subsidiary_ids }。
//NULL は未設定 (現行の配送規則)、読めない明示設定は無効 (configured: true・enabled: false・scope none)
lapilli::Json notification_preference_json(const std::optional<std::string>& raw);

//GET /v1/project-codes の 1 件 (監査項目・時刻・origin は出さない)
lapilli::Json response_row_json(const ProjectCodeRow& row);
//GET /v1/project-codes の本体
lapilli::Json list_json(const std::vector<ProjectCodeRow>& rows);
//GET /v1/project-codes/admin の本体
lapilli::Json admin_json(const std::vector<ProjectCodeRow>& rows, const std::map<std::string, std::vector<std::string>>& renamed_from);
//GET /v1/project-codes/:code/origin の本体 { code, repo_origin }。GitHub の URL として読めない保存値は null
lapilli::Json origin_view_json(const ProjectCodeRow& row);

//Discord の文字数の上限に収め、切ったことを書き添える (TS 版 clipProjectCodeList。長さは JS の UTF-16 の数え方)
std::string clip_project_code_list(std::string_view value, long long max_length);

} // namespace concordia::projects
