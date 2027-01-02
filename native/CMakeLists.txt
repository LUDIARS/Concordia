# Concordia (Cc) の C++ 版。新しい役割 (サービスの Hub と、精査・配分だけをする管制) に合わせて作り直す。
# 計画: spec/plan/2026-12-14-cpp-rewrite.md。TS 版 (src/) は突き合わせの相手として残す。
#
# 依存は Lapilli (lib/lapilli のサブモジュール) が許すものだけ:
#   C++23 (利用者の指示、2026-12-24) / OS API / Boost 1.87 のヘッダ / nlohmann_json 3.11.3 / OpenSSL 3 / Lorica / システムの SQLite3
# サービス間の通信だけは Celeritas (と、それが使う Portus) を足す (cmake/ConcordiaChainDependencies.cmake)
# Cc は LLM を起動しないので Lapilli::one_shot は作らない。
cmake_minimum_required(VERSION 3.25)
project(ConcordiaNative VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
	set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# std::expected をそのまま使う (RULE_CODE_CPP §C1.7・§C5.1)。使えない組 (clang 18 と libstdc++ など) は、型が無いという大量の誤りになる前に止める
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_FLAGS "${CMAKE_CXX23_STANDARD_COMPILE_OPTION}")
check_cxx_source_compiles("#include <expected>
#ifndef __cpp_lib_expected
#error no std::expected
#endif
int main() { return 0; }" CONCORDIA_HAS_STD_EXPECTED)
unset(CMAKE_REQUIRED_FLAGS)
if(NOT CONCORDIA_HAS_STD_EXPECTED)
	message(FATAL_ERROR "このコンパイラと標準ライブラリの組には std::expected が無い。GCC 13 以上、clang 19 以上 (libstdc++ のとき)、または MSVC 2022 を使う")
endif()

option(CONCORDIA_NATIVE_TESTS "Build the Concordia native tests" ON)
option(CONCORDIA_NATIVE_FUZZ "Build the libFuzzer targets (clang only)" OFF)
set(CONCORDIA_LAPILLI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../lib/lapilli" CACHE PATH "Lapilli checkout (default: the submodule)")

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/ConcordiaChainDependencies.cmake")
concordia_provide_lorica()

# Lapilli native: core / crypto / net。one_shot は持たない (Cc は claude -p / codex exec を起動しない)。
set(LAPILLI_NATIVE_ONE_SHOT OFF CACHE BOOL "" FORCE)
set(LAPILLI_NATIVE_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${CONCORDIA_LAPILLI_DIR}/native" "${CMAKE_BINARY_DIR}/_lapilli_native")
# lapilli::sqlite (TS 版と同じ SQLite のファイルを読み書きする)
add_subdirectory("${CONCORDIA_LAPILLI_DIR}/cpp/sqlite" "${CMAKE_BINARY_DIR}/_lapilli_sqlite")
concordia_provide_celeritas()

function(concordia_configure_target target)
	target_compile_features(${target} PUBLIC cxx_std_23)
	if(MSVC)
		# 標準の std::getenv を MSVC が非推奨と扱い、/sdl で誤りになるのを止める
		target_compile_options(${target} PRIVATE /utf-8 /W4 /permissive- /bigobj /MP)
		target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 _CRT_SECURE_NO_WARNINGS)
	else()
		target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
	endif()
	lorica_harden_target(${target})
endfunction()

#移植したテストは POSIX の関数 (mkdtemp・setenv など) を使う。MSVC のときだけ置き換えを先に読み込む
function(concordia_configure_test target)
	concordia_configure_target(${target})
	if(MSVC)
		target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/tests/support/msvc")
		target_compile_options(${target} PRIVATE /FIposix_shim.hpp)
	endif()
endfunction()

# 判定 (I/O を持たない) と口 (port) の実装をまとめた本体のライブラリ。実行ファイルとテストが使う。
add_library(concordia_core STATIC
	src/config/mode.cpp
	src/config/env.cpp
	src/settings/definition.cpp
	src/settings/definitions/core.cpp
	src/settings/definitions/chat.cpp
	src/settings/definitions/session.cpp
	src/settings/definitions/platform.cpp
	src/settings/definitions/operations.cpp
	src/settings/definitions/modules.cpp
	src/settings/registry.cpp
	src/settings/config_tables.cpp
	src/settings/resolve.cpp
	src/settings/apply.cpp
	src/settings/bot_config.cpp
	src/settings/github_config.cpp
	src/app/cernere_link.cpp
	src/app/bot_switch.cpp
	src/admin/admin_settings.cpp
	src/shared/iso_time.cpp
	src/shared/text.cpp
	src/shared/unicode.cpp
	src/shared/repo_origin.cpp
	src/shared/periodic.cpp
	src/notify/discord_rest.cpp
	src/notify/discord_config.cpp
	src/notify/status_channel.cpp
	src/notify/discord_gateway_session.cpp
	src/notify/discord_gateway.cpp
	src/notify/discord_interactions.cpp
	src/notify/discord_commands.cpp
	src/notify/release_commands.cpp
	src/control_cards/reminder.cpp
	src/shared/secret_box.cpp
	src/bounty/actio.cpp
	src/bounty/discord.cpp
	src/bounty/domain.cpp
	src/bounty/events.cpp
	src/bounty/fix.cpp
	src/bounty/intake_service.cpp
	src/bounty/judgement.cpp
	src/bounty/store.cpp
	src/bounty/texts.cpp
	src/bounty/triage.cpp
	src/private_rooms/channel.cpp
	src/private_rooms/hideout.cpp
	src/private_rooms/reports.cpp
	src/auto_loop/answer.cpp
	src/auto_loop/business_day.cpp
	src/auto_loop/report.cpp
	src/auto_loop/reporter.cpp
	src/auto_loop/store.cpp
	src/auto_loop/view.cpp
	src/session_runs/answers.cpp
	src/session_runs/calls.cpp
	src/session_runs/catalog.cpp
	src/session_runs/claims.cpp
	src/session_runs/contract.cpp
	src/session_runs/epoch.cpp
	src/session_runs/ledger.cpp
	src/harness_events/batch.cpp
	src/harness_ledger/ledger.cpp
	src/control_view/board.cpp
	src/state_mirror/envelope.cpp
	src/state_mirror/list_reporter.cpp
	src/state_mirror/mirror.cpp
	src/state_mirror/outbox.cpp
	src/state_mirror/revisor_reporter.cpp
	src/event_feed/event.cpp
	src/event_feed/followers.cpp
	src/event_feed/ledger.cpp
	src/event_feed/sights.cpp
	src/event_feed/view.cpp
	src/loops/definitions.cpp
	src/loops/transition.cpp
	src/loops/step_store.cpp
	src/loops/work_readers.cpp
	src/loops/schedule_readers.cpp
	src/loops/flow_readers.cpp
	src/loops/path_counts.cpp
	src/loops/watcher.cpp
	src/loops/view.cpp
	src/loops/page.cpp
	src/github_issues/domain.cpp
	src/github_issues/gateway.cpp
	src/github_issues/service.cpp
	src/github_issues/store.cpp
	src/github_issues/texts.cpp
	src/relay_health/ledgers.cpp
	src/relay_health/send_log.cpp
	src/relay_health/stall.cpp
	src/management/breaker.cpp
	src/management/cf_access.cpp
	src/management/discord.cpp
	src/management/dispatcher.cpp
	src/management/domain.cpp
	src/management/event_log.cpp
	src/management/mcp_server.cpp
	src/management/service.cpp
	src/control_cards/schema.cpp
	src/control_cards/repository.cpp
	src/hub/hub_status.cpp
	src/harness/environment_policy.cpp
	src/hub/display_state.cpp
	src/hub/attention_tracker.cpp
	src/hub/notify_throttle.cpp
	src/hub/hub_config.cpp
	src/hub/hub_board.cpp
	src/hub/hub_reader.cpp
	src/hub/hub_card_sink.cpp
	src/gen5/steps.cpp
	src/gen5/project_code.cpp
	src/gen5/status.cpp
	src/gen5/cycle.cpp
	src/gen5/review.cpp
	src/gen5/keys.cpp
	src/gen5/status_service.cpp
	src/gen5/status_json.cpp
	src/gen5/sqlite_sources.cpp
	src/gen5/excubitor_services.cpp
	src/excubitor/client.cpp
	src/excubitor/service_port.cpp
	src/actio/chat_proxy.cpp
	src/actio/failure.cpp
	src/actio/binding.cpp
	src/actio/acting_for.cpp
	src/actio/task_pages.cpp
	src/actio/transport.cpp
	src/actio/task_client.cpp
	src/actio/runtime.cpp
	src/taskflow/collation.cpp
	src/taskflow/policy.cpp
	src/taskflow/report.cpp
	src/taskflow/scan.cpp
	src/taskflow/repository.cpp
	src/taskflow/runtime.cpp
	src/taskflow/overview.cpp
	src/gen5/actio_tasks.cpp
	src/gen5/adoption_job.cpp
	src/gen5/conflux_client.cpp
	src/gen5/project_config.cpp
	src/gen5/job_store.cpp
	src/gen5/job_runner.cpp
	src/gen5/implement_job.cpp
	src/gen5/stage_tracker.cpp
	src/gen5/driver.cpp
	src/gen5/driver_adapters.cpp
	src/gen5/driver_runtime.cpp
	src/federation/task_policy.cpp
	src/federation/chat_frames.cpp
	src/federation/protocol.cpp
	src/federation/task_ledger.cpp
	src/federation/task_store.cpp
	src/delegation/desk.cpp
	src/federation/transport_policy.cpp
	src/federation/sites_repo.cpp
	src/federation/entrance.cpp
	src/federation/listener.cpp
	src/federation/task_json.cpp
	src/federation/runtime.cpp
	src/federation/ledger_distributor.cpp
	src/service_status/snapshot.cpp
	src/service_status/mesh.cpp
	src/service_status/visibility.cpp
	src/service_status/projection.cpp
	src/service_status/render.cpp
	src/service_status/selection.cpp
	src/service_status/publisher.cpp
	src/service_status/client.cpp
	src/http/routes.cpp
	src/http/slow_lane.cpp
	src/http/bounty_routes.cpp
	src/http/private_channel_routes.cpp
	src/http/management_remote.cpp
	src/http/management_routes.cpp
	src/http/relay_health_routes.cpp
	src/http/auto_loop_routes.cpp
	src/http/nexus_settings_routes.cpp
	src/http/loops_routes.cpp
	src/http/event_feed_routes.cpp
	src/http/github_routes.cpp
	src/http/sprint_routes.cpp
	src/http/access.cpp
	src/http/local_names.cpp
	src/http/actio_chat_routes.cpp
	src/web_sso/policy.cpp
	src/web_sso/config.cpp
	src/web_sso/session.cpp
	src/web_sso/gate.cpp
	src/web_sso/admin_actor.cpp
	src/web_sso/project_channel.cpp
	src/web_sso/login_ticket.cpp
	src/web_sso/link_store.cpp
	src/web_sso/cernere_link.cpp
	src/http/login_door.cpp
	src/staff/roles.cpp
	src/staff/owner_principal.cpp
	src/staff/authorization.cpp
	src/staff/repository.cpp
	src/http/staff_routes.cpp
	src/projects/registry.cpp
	src/projects/registry_write.cpp
	src/projects/views.cpp
	src/projects/resolver.cpp
	src/http/project_code_routes.cpp
	src/http/project_code_write_routes.cpp
	src/http/taskflow_routes.cpp
	src/pr/normalize.cpp
	src/pr/records.cpp
	src/pr/queue.cpp
	src/pr/gh.cpp
	src/pr/sync.cpp
	src/pr/revisor.cpp
	src/pr/local_listing.cpp
	src/pr/revisor_config.cpp
	src/pr/channel.cpp
	src/pr/commands.cpp
	src/pr/revisor_work.cpp
	src/pr/revisor_write.cpp
	src/pr/revisor_repositories.cpp
	src/pr/merge.cpp
	src/pr/submission.cpp
	src/pr/notices.cpp
	src/conflux/merge_return.cpp
	src/checkouts/claims.cpp
	src/release/confirm_runs.cpp
	src/release/clones.cpp
	src/release/confirm.cpp
	src/deploy/notices.cpp
	src/deploy/ledgers.cpp
	src/deploy/notice_desk.cpp
	src/deploy/checkout_deploy.cpp
	src/deploy/runtime.cpp
	src/deploy/subsidiary_targets.cpp
	src/http/deploy_routes.cpp
	src/checkouts/lock.cpp
	src/http/pr_routes.cpp
	src/http/revisor_write_routes.cpp
	src/http/zod_check.cpp
	src/http/zod_schema.cpp
	src/http/admin_guard.cpp
	src/http/admin_settings_routes.cpp
	src/http/bot_admin_routes.cpp
	src/http/integration_admin_routes.cpp
	src/http/testing_routes.cpp
	src/http/desk_routes.cpp
	src/agent_instructions/policy.cpp
	src/agent_instructions/repository.cpp
	src/http/instructions_routes.cpp
	src/sessions/repository.cpp
	src/http/session_routes.cpp
	src/http/ws_server.cpp
	src/desk/policy.cpp
	src/desk/repository.cpp
	src/desk/service.cpp
	src/daily_goals/ai.cpp
	src/daily_goals/checkpoint.cpp
	src/daily_goals/close.cpp
	src/daily_goals/day.cpp
	src/daily_goals/day_store.cpp
	src/daily_goals/discord.cpp
	src/daily_goals/domain.cpp
	src/daily_goals/evidence.cpp
	src/daily_goals/git_log.cpp
	src/daily_goals/goal_store.cpp
	src/daily_goals/intake.cpp
	src/daily_goals/journal.cpp
	src/daily_goals/judgment.cpp
	src/daily_goals/reading.cpp
	src/daily_goals/schema.cpp
	src/daily_goals/service.cpp
	src/daily_goals/texts.cpp
	src/proposals/cards.cpp
	src/proposals/device_keys.cpp
	src/proposals/digest.cpp
	src/proposals/domain.cpp
	src/proposals/service.cpp
	src/proposals/store.cpp
	src/ai/budget.cpp
	src/ai/price.cpp
	src/ai/work_budget.cpp
	src/thinking/desk.cpp
	src/thinking/ledger.cpp
	src/thinking/package.cpp
	src/review_relay/ask.cpp
	src/review_relay/ledger.cpp
	src/dictionary/builtin.cpp
	src/dictionary/inject_editor.cpp
	src/dictionary/memories.cpp
	src/dictionary/rules.cpp
	src/dictionary/secret_scan.cpp
	src/dictionary/sharing.cpp
	src/dictionary/sharing_sources.cpp
	src/dictionary/skill_catalog.cpp
	src/dictionary/skills.cpp
	src/dictionary/use_cases.cpp
	src/dictionary/skill_bindings.cpp
	src/cron/instructions.cpp
	src/cron/jobs.cpp
	src/cron/mail_sweep.cpp
	src/cron/policy.cpp
	src/cron/schedule.cpp
	src/cron/sources.cpp
	src/director/patrol.cpp
	src/director/service.cpp
	src/director/store.cpp
	src/reactions/entries.cpp
	src/reactions/policy.cpp
	src/reactions/runner.cpp
	src/reactions/vocabulary.cpp
	src/desk/router.cpp
	src/desk/cards.cpp
	src/desk/discord.cpp
	src/http/federation_routes.cpp
	src/http/empty_routes.cpp
	src/http/monitor_routes.cpp
	src/http/nexus_routes.cpp
	src/http/nexus_caller.cpp
	src/http/hook_log_routes.cpp
	src/http/session_chat_routes.cpp
	src/http/work_routes.cpp
	src/http/gate_facts_routes.cpp
	src/http/session_run_routes.cpp
	src/http/worker_token_routes.cpp
	src/http/review_order_routes.cpp
	src/http/loop_call.cpp
	src/http/change_proposal_routes.cpp
	src/http/cost_routes.cpp
	src/http/org_routes.cpp
	src/http/ai_budget_routes.cpp
	src/http/card_answer_way.cpp
	src/http/interface_routes.cpp
	src/interfaces/assistant_passes.cpp
	src/interfaces/catalog.cpp
	src/interfaces/catalog_table.cpp
	src/interfaces/catalog_screens_control.cpp
	src/interfaces/catalog_screens_review.cpp
	src/interfaces/catalog_screens_talk.cpp
	src/interfaces/catalog_screens_org.cpp
	src/interfaces/catalog_screens_settings.cpp
	src/interfaces/cli.cpp
	src/interfaces/worker_token_command.cpp
	src/interfaces/clients.cpp
	src/interfaces/fields.cpp
	src/interfaces/mcp.cpp
	src/interfaces/mcp_rpc.cpp
	src/interfaces/remote.cpp
	src/interfaces/slow_operations.cpp
	src/http/discussion_routes.cpp
	src/discussion/answer.cpp
	src/discussion/answerer.cpp
	src/discussion/attachments.cpp
	src/discussion/document.cpp
	src/discussion/evidence.cpp
	src/discussion/facilitator.cpp
	src/discussion/link_reader.cpp
	src/discussion/local_search.cpp
	src/discussion/notice.cpp
	src/discussion/notion.cpp
	src/discussion/notion_reads.cpp
	src/discussion/policy.cpp
	src/discussion/posts.cpp
	src/discussion/store.cpp
	src/app/discussion_runtime.cpp
	src/app/knowledge_runtime.cpp
	src/http/knowledge_routes.cpp
	src/knowledge/article.cpp
	src/knowledge/delivery.cpp
	src/knowledge/evaluation.cpp
	src/knowledge/fetch.cpp
	src/knowledge/intake.cpp
	src/knowledge/review_page.cpp
	src/knowledge/store.cpp
	src/knowledge/worker.cpp
	src/knowledge_search/answer.cpp
	src/knowledge_search/corpus.cpp
	src/knowledge_search/okf.cpp
	src/knowledge_search/rank.cpp
	src/knowledge_search/service.cpp
	src/knowledge_search/slack.cpp
	src/knowledge_search/store.cpp
	src/http/dictionary_routes.cpp
	src/http/inject_routes.cpp
	src/http/setup_routes.cpp
	src/http/sharing_nexus_routes.cpp
	src/http/sharing_routes.cpp
	src/http/sharing_schema.cpp
	src/http/use_case_routes.cpp
	src/http/daily_goal_routes.cpp
	src/http/proposal_routes.cpp
	src/http/cron_job_routes.cpp
	src/http/director_routes.cpp
	src/http/instruction_routes.cpp
	src/http/reaction_routes.cpp
	src/http/owner_entry_routes.cpp
	src/http/service_status_routes.cpp
	src/http/team_discord_routes.cpp
	src/http/line_webhook_routes.cpp
	src/line_webhook/targets.cpp
	src/line_webhook/routing.cpp
	src/line_webhook/replies.cpp
	src/line_webhook/relay.cpp
	src/line_webhook/line_api.cpp
	src/line_webhook/push.cpp
	src/line_webhook/talk_links.cpp
	src/line_webhook/secrets.cpp
	src/line_webhook/hub.cpp
	src/line_webhook/runtime.cpp
	src/line_webhook/notice_push.cpp
	src/http/discord_chat_relay_routes.cpp
	src/chat_relay/targets.cpp
	src/chat_relay/routing.cpp
	src/chat_relay/payload.cpp
	src/chat_relay/replies.cpp
	src/chat_relay/secrets.cpp
	src/chat_relay/service.cpp
	src/chat_relay/surface.cpp
	src/chat_relay/runtime.cpp
	src/http/web_push_routes.cpp
	src/web_push/p256.cpp
	src/web_push/encryption.cpp
	src/web_push/vapid.cpp
	src/web_push/repository.cpp
	src/web_push/subscription_check.cpp
	src/web_push/notification.cpp
	src/web_push/sender.cpp
	src/web_push/reminder_fanout.cpp
	src/web_push/runtime.cpp
	src/slack/config.cpp
	src/slack/text.cpp
	src/slack/web_api.cpp
	src/slack/socket_mode_session.cpp
	src/slack/socket_mode.cpp
	src/slack/slash.cpp
	src/slack/runtime.cpp
	src/shared/redact.cpp
	src/pr/test_workflow.cpp
	src/notify/test_surfaces.cpp
	src/notify/test_forum.cpp
	src/notify/test_forum_discord.cpp
	src/notify/test_forum_sync.cpp
	src/http/test_forum_routes.cpp
	src/notify/review_report_text.cpp
	src/notify/review_report_render.cpp
	src/notify/review_report.cpp
	src/notify/review_report_receipts.cpp
	src/notify/review_report_thread.cpp
	src/notify/test_forum_controls.cpp
	src/notify/test_forum_merge.cpp
	src/notify/test_forum_interaction.cpp
	src/retention/policy.cpp
	src/retention/sweep.cpp
	src/retention/personal_data.cpp
	src/http/privacy_routes.cpp
	src/http/inbox_routes.cpp
	src/http/not_ported_routes.cpp
	src/web/screen_bar.cpp
	src/web/static_site.cpp
	src/nexus/answers.cpp
	src/nexus/hook_log.cpp
	src/nexus/assistant_guide.cpp
	src/nexus/session_chat.cpp
	src/nexus/session_chat_log.cpp
	src/nexus/session_chat_requests.cpp
	src/nexus/secret_shapes.cpp
	src/nexus/work.cpp
	src/nexus/change_proposals.cpp
	src/nexus/line_diff.cpp
	src/nexus/proposal_review.cpp
	src/nexus/work_view.cpp
	src/nexus/gate_facts.cpp
	src/nexus/settings_grants.cpp
	src/nexus/settings_store.cpp
	src/nexus/settings_approval.cpp
	src/nexus/intake.cpp
	src/nexus/session_view.cpp
	src/nexus/machine_view.cpp
	src/nexus/report_body.cpp
	src/nexus/usage.cpp
	src/nexus/usage_view.cpp
	src/org/departments.cpp
	src/org/requester_profiles.cpp
	src/org/store.cpp
	src/org/subsidiaries.cpp
	src/org/teams.cpp
	src/sprints/card.cpp
	src/sprints/delivery.cpp
	src/sprints/input.cpp
	src/sprints/ledger.cpp
	src/teams/cards.cpp
	src/teams/commands.cpp
	src/teams/goal.cpp
	src/teams/guild.cpp
	src/teams/layout.cpp
	src/teams/panel.cpp
	src/teams/roles.cpp
	src/teams/runtime.cpp
	src/teams/surfaces.cpp
	src/app/health.cpp
	src/app/desk_runtime.cpp
	src/app/retention_runtime.cpp
	src/app/bounty_runtime.cpp
	src/app/work_budget_runtime.cpp
	src/app/thinking_runtime.cpp
	src/app/nexus_usage.cpp
	src/app/sharing_runtime.cpp
	src/app/gate_facts_runtime.cpp
	src/app/state_mirror_runtime.cpp
	src/app/nexus_inbound.cpp
	src/app/session_chat_runtime.cpp
	src/app/proposal_dictionary.cpp
	src/app/daily_goal_runtime.cpp
	src/app/proposal_runtime.cpp
	src/app/cron_runtime.cpp
	src/app/director_runtime.cpp
	src/app/reaction_runtime.cpp
	src/app/private_rooms_runtime.cpp
	src/app/management_runtime.cpp
	src/app/relay_health_runtime.cpp
	src/app/auto_loop_runtime.cpp
	src/app/nexus_settings_runtime.cpp
	src/app/session_run_runtime.cpp
	src/app/event_feed_runtime.cpp
	src/app/loops_runtime.cpp
	src/app/github_issue_runtime.cpp
)
target_include_directories(concordia_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(concordia_core PUBLIC Lapilli::core Lapilli::crypto Lapilli::net lapilli::sqlite PRIVATE lapilli_boost)
concordia_configure_target(concordia_core)

add_executable(concordia src/main.cpp src/config/local_secrets.cpp)
if(WIN32)
	target_sources(concordia PRIVATE src/config/private_directory_win.cpp)
	target_link_libraries(concordia PRIVATE advapi32)
else()
	target_sources(concordia PRIVATE src/config/private_directory_posix.cpp)
endif()
target_link_libraries(concordia PRIVATE concordia_core concordia_ana concordia_chain concordia_worker_gate concordia_custom_frontend concordia_declarative_ui concordia_federation_join)
concordia_configure_target(concordia)
concordia_place_runtime_dlls(concordia)

#dots の PC で動く CDGD のマネジメントの MCP server (stdio)
add_executable(concordia-management-mcp src/management_mcp_main.cpp)
target_link_libraries(concordia-management-mcp PRIVATE concordia_core)
concordia_configure_target(concordia-management-mcp)
# Cc の 3 つの口のうち CLI と MCP (計画の決定 81)
add_executable(concordia-cli src/cli_main.cpp)
target_link_libraries(concordia-cli PRIVATE concordia_core)
concordia_configure_target(concordia-cli)
add_executable(concordia-mcp src/mcp_main.cpp)
target_link_libraries(concordia-mcp PRIVATE concordia_core)
concordia_configure_target(concordia-mcp)

# 届ける 1 組 (native/tools/package.mjs)。実行ファイルと、OS の部品でない共有ライブラリを 1 つのフォルダに並べる
set(CONCORDIA_PROGRAMS concordia concordia-cli concordia-mcp concordia-management-mcp)
if(UNIX)
	set_target_properties(${CONCORDIA_PROGRAMS} PROPERTIES INSTALL_RPATH "$ORIGIN")
endif()
install(TARGETS ${CONCORDIA_PROGRAMS} RUNTIME DESTINATION . COMPONENT package)
if(WIN32)
	# vcpkg の DLL は、ビルドが実行ファイルの隣に写している
	install(DIRECTORY "$<TARGET_FILE_DIR:concordia>/" DESTINATION . COMPONENT package FILES_MATCHING PATTERN "*.dll")
else()
	install(TARGETS lorica_contracts LIBRARY DESTINATION . COMPONENT package NAMELINK_SKIP)
endif()


if(CONCORDIA_NATIVE_TESTS)
	enable_testing()
	find_package(Python3 COMPONENTS Interpreter QUIET)
	if(Python3_Interpreter_FOUND)
		add_test(NAME parent_local_secrets COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/local_secrets.py" "$<TARGET_FILE:concordia>")
		set_tests_properties(parent_local_secrets PROPERTIES TIMEOUT 90)
	endif()
	# 突き合わせの期待値 (Node 版が書き出した JSON) の置き場
	set(CONCORDIA_PARITY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/parity/fixtures")

	foreach(name
		environment_policy
		mode
		iso_time
		hub_status
		display_state
		attention_tracker
		notify_throttle
		hub_config
		hub_board
		hub_reader
		text
		control_cards
		hub_card_sink
		gen5_status
		gen5_cycle
		gen5_review
		gen5_service
		gen5_sources
		slow_lane
		event_log
		gen5_config
		gen5_jobs
		gen5_driver
		gen5_implement
		federation_policy
		federation_protocol
		federation_ledger
		service_delegation
		federation_listener
		secret_box
		mesh
		projection
		routes
		web_sso
		web_sso_channel
		web_sso_channel_outage
		web_sso_link
		staff
		federation_sites
		nexus_intake
		monitor
		nexus_usage
		nexus_hook_log
		nexus_work
		nexus_gate_facts
		session_chat
		session_chat_link
		nexus_proposals
		reminders
		status_channel
		discord_gateway
		line_webhook
		line_webhook_hub
		line_webhook_hub_reply
		line_webhook_admin
		line_webhook_runtime
		chat_relay
		chat_relay_surface
		web_push
		slack
		slack_runtime
		slack_socket
		slack_reconnect
		projects
		excubitor
		actio
		gen5_actio
		taskflow
		taskflow_routes
		pr
		revisor_write
		merge_observer
		checkouts
		testing_claims
		release_confirm
		deploy_notices
		checkout_deploy
		desk
		desk_routes
		test_forum
		test_forum_post
		test_forum_sync
		test_forum_admin
		review_report
		retention
		web_static
		zod_schema
		settings
		bot_config
		project_codes_write
		org_registry
		thinking_ledger
		thinking_runtime
		ai_budget
		interfaces
		assistant_chat
		daily_goals
		daily_goals_runtime
		knowledge
		team_discussion
		team_discussion_answer
		team_discussion_delegated
		team_discussion_sources
		dictionary
		dictionary_more
		dictionary_sharing
		launch_proposals
		reactions
		director
		cron_agents
		cron_retry
		team_discord
		actio_chat
		sprints
		bounty
		bounty_runtime
		private_rooms
		management_mcp
		management
		management_remote
		relay_health
		auto_loop
		nexus_settings
		loop_call
		session_runs_rules
		session_runs_flow
		session_runs_restore
		state_mirror
		state_mirror_reporter
		harness_ledger
		control_view
		review_relay
		loops
		loops_view
		event_feed
		event_feed_runtime
		local_names
		github_issues
		org_notices
		unicode
		service_work
		agent_instructions
		desk_muse
		sessions
		ws_server
	)
		add_executable(concordia_test_${name} tests/${name}_test.cpp)
		target_link_libraries(concordia_test_${name} PRIVATE concordia_core Lapilli::test_main)
		target_compile_definitions(concordia_test_${name} PRIVATE CONCORDIA_PARITY_DIR="${CONCORDIA_PARITY_DIR}")
		concordia_configure_test(concordia_test_${name})
		add_test(NAME concordia.${name} COMMAND concordia_test_${name})
	endforeach()
	#本物の Revisor とつなぐ試験 (tests/e2e/state_mirror_revisor.mjs) の片側。CTest には入れない
	add_executable(concordia_state_mirror_trial tests/e2e/state_mirror_trial.cpp)
	target_link_libraries(concordia_state_mirror_trial PRIVATE concordia_worker)
	concordia_configure_target(concordia_state_mirror_trial)
	#考える仕事を頼む機能のふり (tests/e2e/session_run_loop.mjs)。CTest には入れない
	add_executable(concordia_thinking_asker tests/e2e/thinking_asker.cpp)
	target_link_libraries(concordia_thinking_asker PRIVATE concordia_core)
	concordia_configure_target(concordia_thinking_asker)
	#管制の実行ファイルに、AI の宛先と鍵の名前が無いこと (計画の決定 92)
	add_test(NAME concordia.no_ai_parts COMMAND ${CMAKE_COMMAND}
		"-DBINARIES=$<TARGET_FILE:concordia>|$<TARGET_FILE:concordia-management-mcp>|$<TARGET_FILE:concordia-cli>|$<TARGET_FILE:concordia-mcp>"
		-P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckNoAiParts.cmake)
	#gh の起動のテストは身代わりの実行ファイルを gh として置く
	add_executable(concordia_fake_gh parity/tools/fake_gh.cpp)
	concordia_configure_target(concordia_fake_gh)
	add_dependencies(concordia_test_pr concordia_fake_gh)
	target_compile_definitions(concordia_test_pr PRIVATE CONCORDIA_FAKE_GH="$<TARGET_FILE:concordia_fake_gh>")
	#連合の口のテストは Beast の WebSocket を拠点の側として使う
	target_link_libraries(concordia_test_federation_listener PRIVATE lapilli_boost)
	target_link_libraries(concordia_test_session_chat_link PRIVATE lapilli_boost)
	#Cernere の project WS のテストは Beast の WebSocket を Cernere の側として使う
	target_link_libraries(concordia_test_web_sso_channel PRIVATE lapilli_boost)
	target_link_libraries(concordia_test_web_sso_channel_outage PRIVATE lapilli_boost)
	target_link_libraries(concordia_test_web_sso_link PRIVATE lapilli_boost)
	#Discord の Gateway のテストは Beast の WebSocket を Discord の側として使う
	target_link_libraries(concordia_test_discord_gateway PRIVATE lapilli_boost)
	#Slack の Socket Mode のテストは Beast の WebSocket を Slack の側として使う
	target_link_libraries(concordia_test_slack_socket PRIVATE lapilli_boost)
	target_link_libraries(concordia_test_slack_reconnect PRIVATE lapilli_boost)
	#/ws のテストは Beast の WebSocket を Lictor の側として使う
	target_link_libraries(concordia_test_ws_server PRIVATE lapilli_boost)
endif()

# ANA-Cc (運営エンジン)
add_subdirectory(src/ana)

# サービス間の通信
add_subdirectory(src/chain)

# 各環境に置く子の Cc (別のプログラム)
add_subdirectory(src/worker_gate)
add_subdirectory(src/worker)

# 個人の画面 (カスタマイズドフロントエンド) を受ける専用の口と、管理者の画面
add_subdirectory(src/custom_frontend)

# まだ登録の無い拠点からの接続の申請
add_subdirectory(src/federation_join)

# Cc 自身の画面を、MONAD の画面の宣言から描いて出す所
add_subdirectory(src/declarative_ui)

# カードの催促を、窓の無い行動に分けた試作。本番の実行ファイルには入らない
add_subdirectory(src/control_cards)

# 外から届く入力の読み取りの fuzz とコーパス回帰 (RULE_CODE_CPP §C3.8)
add_subdirectory(fuzz)
