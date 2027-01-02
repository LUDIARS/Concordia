# ANA-Cc (運営エンジン)。設計: spec/design/ana-cc-neon-review/、この実装の決めごと: spec/feature/ana-cc.md。
# concordia_core の部品 (SQLite・HTTP・管制カード・Actio・Revisor の読み口) を使う側で、concordia_core からは参照しない。
# 部位ごとに sources.cmake を持つ (CONCORDIA_ANA_SOURCES と CONCORDIA_ANA_TESTS に足す)。
set(CONCORDIA_ANA_SOURCES)
set(CONCORDIA_ANA_TESTS)
foreach(part contract ledger engine services wire evidence connect workflows surface)
	include("${CMAKE_CURRENT_SOURCE_DIR}/${part}/sources.cmake" OPTIONAL)
endforeach()

add_library(concordia_ana STATIC ${CONCORDIA_ANA_SOURCES})
target_include_directories(concordia_ana PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(concordia_ana PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(concordia_ana PUBLIC concordia_core PRIVATE lapilli_boost)
concordia_configure_target(concordia_ana)

if(CONCORDIA_NATIVE_TESTS)
	add_executable(concordia_ana_studio_test_host EXCLUDE_FROM_ALL "${PROJECT_SOURCE_DIR}/tests/ana/studio_host.cpp")
	target_link_libraries(concordia_ana_studio_test_host PRIVATE concordia_ana)
	target_include_directories(concordia_ana_studio_test_host PRIVATE "${PROJECT_SOURCE_DIR}/tests")
	target_compile_definitions(concordia_ana_studio_test_host PRIVATE CONCORDIA_ANA_FIXTURE_DIR="${PROJECT_SOURCE_DIR}/tests/ana/fixtures")
	if(CONCORDIA_TEST_PROGRAMS_DIR)
		target_include_directories(concordia_ana_studio_test_host PRIVATE "${CONCORDIA_TEST_PROGRAMS_DIR}")
		target_compile_definitions(concordia_ana_studio_test_host PRIVATE CONCORDIA_TEST_PROGRAMS)
	endif()
	concordia_configure_test(concordia_ana_studio_test_host)

	foreach(name IN LISTS CONCORDIA_ANA_TESTS)
		add_executable(concordia_test_ana_${name} "${PROJECT_SOURCE_DIR}/tests/ana/${name}_test.cpp")
		target_link_libraries(concordia_test_ana_${name} PRIVATE concordia_ana Lapilli::test_main)
		target_include_directories(concordia_test_ana_${name} PRIVATE "${PROJECT_SOURCE_DIR}/tests")
		target_compile_definitions(concordia_test_ana_${name} PRIVATE
			CONCORDIA_ANA_FIXTURE_DIR="${PROJECT_SOURCE_DIR}/tests/ana/fixtures")
		concordia_configure_test(concordia_test_ana_${name})
		add_test(NAME concordia.ana.${name} COMMAND concordia_test_ana_${name})
	endforeach()
endif()

# Offline contract test port. No HTTP listener, token or provider connection.
if(CONCORDIA_NATIVE_TESTS)
	add_executable(concordia_ana_fixture "${PROJECT_SOURCE_DIR}/tests/ana/skills_fixture.cpp")
	target_link_libraries(concordia_ana_fixture PRIVATE concordia_ana)
	target_include_directories(concordia_ana_fixture PRIVATE "${PROJECT_SOURCE_DIR}/tests")
	target_compile_definitions(concordia_ana_fixture PRIVATE CONCORDIA_ANA_FIXTURE_DIR="${PROJECT_SOURCE_DIR}/tests/ana/fixtures")
	concordia_configure_test(concordia_ana_fixture)
endif()

# Explicit acceptance target only. No listener or workflow entry in the application.
if(CONCORDIA_NATIVE_TESTS)
	add_executable(concordia_ana_isolated EXCLUDE_FROM_ALL "${PROJECT_SOURCE_DIR}/tests/ana/isolated/host.cpp")
	target_link_libraries(concordia_ana_isolated PRIVATE concordia_ana Lapilli::net)
	target_include_directories(concordia_ana_isolated PRIVATE "${PROJECT_SOURCE_DIR}/tests")
	target_compile_definitions(concordia_ana_isolated PRIVATE CONCORDIA_ANA_FIXTURE_DIR="${PROJECT_SOURCE_DIR}/tests/ana/fixtures")
	concordia_configure_test(concordia_ana_isolated)
endif()

# ワークフローの画面と判断カードを、窓の無い行動に分けた試作 (spec/plan/2027-01-02-monad-workflow-trial.md)。本番の実行ファイルには入らない。
if(CONCORDIA_NATIVE_TESTS AND NOT WIN32)
	include("${PROJECT_SOURCE_DIR}/cmake/Harmony.cmake")
	add_library(concordia_board_acts OBJECT surface/board_monad.cpp engine/answer_monad.cpp)
	add_library(concordia_board_trial STATIC surface/board_edges.cpp $<TARGET_OBJECTS:concordia_board_acts>)
	concordia_harmony(concordia_board_trial "${PROJECT_SOURCE_DIR}/../monad/harmony/workflow-board.harmony.json"
		"${PROJECT_SOURCE_DIR}/../monad/harmony/workflow-answer.harmony.json")
	foreach(target IN ITEMS concordia_board_acts concordia_board_trial)
		target_link_libraries(${target} PUBLIC concordia_ana)
		concordia_configure_target(${target})
	endforeach()

	add_executable(concordia_test_workflow_board "${PROJECT_SOURCE_DIR}/tests/monad/workflow_board_test.cpp")
	target_link_libraries(concordia_test_workflow_board PRIVATE concordia_board_trial concordia_reminder_trial Lapilli::test_main)
	target_include_directories(concordia_test_workflow_board PRIVATE "${PROJECT_SOURCE_DIR}/tests")
	target_compile_definitions(concordia_test_workflow_board PRIVATE CONCORDIA_ANA_FIXTURE_DIR="${PROJECT_SOURCE_DIR}/tests/ana/fixtures")
	concordia_configure_test(concordia_test_workflow_board)
	add_test(NAME concordia.monad.workflow_board COMMAND concordia_test_workflow_board)
	if(CMAKE_NM AND NOT APPLE)
		#使ってよいのは、渡した値だけから文や値を作る関数。localeconv と __snprintf_chk は、JSON の数を文字にする所
		add_test(NAME concordia.monad.board_windowless COMMAND "${CMAKE_COMMAND}" "-DNM=${CMAKE_NM}" "-DOBJECTS=$<TARGET_OBJECTS:concordia_board_acts>"
			"-DALLOW=concordia::ana::format_time;concordia::ana::judge_answer;concordia::ana::name_of;concordia::ana::to_json;concordia::ana::FlowDefinition::state;concordia::ana::surface::clock_text;concordia::ana::surface::consequences;concordia::ana::surface::needs_attention;concordia::ana::surface::place_text;concordia::ana::surface::reason_of;concordia::ana::surface::stalled;concordia::ana::surface::status_text;concordia::ana::surface::target_text;concordia::shared::clip_text;lapilli::json::stringify;localeconv;__snprintf_chk;snprintf"
			-P "${PROJECT_SOURCE_DIR}/cmake/CheckWindowless.cmake")
		add_test(NAME concordia.monad.board_windowless_refuses COMMAND "${CMAKE_COMMAND}" "-DNM=${CMAKE_NM}" "-DOBJECTS=$<TARGET_OBJECTS:concordia_board_trial>" -DALLOW=
			-P "${PROJECT_SOURCE_DIR}/cmake/CheckWindowless.cmake")
		set_tests_properties(concordia.monad.board_windowless_refuses PROPERTIES WILL_FAIL TRUE)
	endif()
endif()
if(CONCORDIA_NATIVE_BENCH AND TARGET concordia_board_trial)
	add_executable(concordia_bench_workflow "${PROJECT_SOURCE_DIR}/bench/workflow_bench.cpp")
	target_link_libraries(concordia_bench_workflow PRIVATE concordia_board_trial)
	target_include_directories(concordia_bench_workflow PRIVATE "${PROJECT_SOURCE_DIR}/tests")
	target_compile_definitions(concordia_bench_workflow PRIVATE CONCORDIA_ANA_FIXTURE_DIR="${PROJECT_SOURCE_DIR}/tests/ana/fixtures")
	concordia_configure_target(concordia_bench_workflow)
	target_link_options(concordia_bench_workflow PRIVATE -Wl,--wrap=sqlite3_prepare_v2)
endif()
