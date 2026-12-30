// Domain: configuration
// 設定の登録簿の項目の一覧 (セクションの組ごと)。集めて検査するのは registry.cpp。
#pragma once
#include "settings/definition.hpp"

namespace concordia::settings {

std::vector<SettingDefinition> core_settings();
std::vector<SettingDefinition> workspace_settings();
std::vector<SettingDefinition> discord_settings();
std::vector<SettingDefinition> slack_settings();
std::vector<SettingDefinition> llm_settings();
std::vector<SettingDefinition> session_settings();
std::vector<SettingDefinition> compaction_settings();
std::vector<SettingDefinition> delegation_settings();
std::vector<SettingDefinition> harness_settings();
std::vector<SettingDefinition> service_settings();
std::vector<SettingDefinition> observability_settings();
std::vector<SettingDefinition> logging_settings();
std::vector<SettingDefinition> cache_settings();
std::vector<SettingDefinition> workflow_settings();
std::vector<SettingDefinition> pr_queue_settings();
std::vector<SettingDefinition> github_issue_settings();
std::vector<SettingDefinition> federation_settings();
std::vector<SettingDefinition> management_settings();
std::vector<SettingDefinition> runtime_settings();
std::vector<SettingDefinition> glab_unity_hub_settings();
std::vector<SettingDefinition> powershell_settings();
std::vector<SettingDefinition> io_voice_settings();
std::vector<SettingDefinition> owner_principal_settings();

} // namespace concordia::settings
