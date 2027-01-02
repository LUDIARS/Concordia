# カードの催促を、窓の無い行動に分けた試作 (spec/plan/2027-01-02-monad-reminder-trial.md)。本番の実行ファイルには入らない。
if(NOT CONCORDIA_NATIVE_TESTS OR WIN32)	#比べる試験と測定のためだけの物。試験は Linux で回す
	return()
endif()
include("${PROJECT_SOURCE_DIR}/cmake/Harmony.cmake")

add_executable(concordia_harmony_gen "${PROJECT_SOURCE_DIR}/tools/harmony/harmony_gen.cpp")
target_link_libraries(concordia_harmony_gen PRIVATE Lapilli::core)
concordia_configure_target(concordia_harmony_gen)

# 行動 (外に触らない) と端 (DB、時計) を、別の翻訳単位に分けて持つ
add_library(concordia_reminder_acts OBJECT reminder_monad.cpp answer_monad.cpp)
add_library(concordia_reminder_trial STATIC reminder_edges.cpp answer_edges.cpp $<TARGET_OBJECTS:concordia_reminder_acts>)
target_link_libraries(concordia_reminder_trial PUBLIC concordia_core)
concordia_harmony(concordia_reminder_trial "${PROJECT_SOURCE_DIR}/../monad/harmony/card-reminder.harmony.json"
	"${PROJECT_SOURCE_DIR}/../monad/harmony/card-answer.harmony.json")
foreach(target IN ITEMS concordia_reminder_acts concordia_reminder_trial)
	target_include_directories(${target} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
	target_link_libraries(${target} PUBLIC concordia_core)
	concordia_configure_target(${target})
endforeach()

foreach(name IN ITEMS reminder_monad answer_guess harmony_gen)
	add_executable(concordia_test_${name} "${PROJECT_SOURCE_DIR}/tests/monad/${name}_test.cpp")
	target_link_libraries(concordia_test_${name} PRIVATE concordia_reminder_trial Lapilli::test_main)
	concordia_configure_test(concordia_test_${name})
	concordia_place_runtime_dlls(concordia_test_${name})
	add_test(NAME concordia.monad.${name} COMMAND concordia_test_${name})
endforeach()
add_dependencies(concordia_test_harmony_gen concordia_harmony_gen)
target_compile_definitions(concordia_test_harmony_gen PRIVATE "HARMONY_GEN=\"$<TARGET_FILE:concordia_harmony_gen>\"" "HARMONY_DECLARATIONS=\"${PROJECT_SOURCE_DIR}/../monad/harmony\"")
if(CMAKE_NM AND NOT APPLE)
	add_test(NAME concordia.monad.windowless COMMAND "${CMAKE_COMMAND}" "-DNM=${CMAKE_NM}" "-DOBJECTS=$<TARGET_OBJECTS:concordia_reminder_acts>"
		"-DALLOW=concordia::shared::clip_text;concordia::control_cards::neutralize_mentions;concordia::control_cards::reminder_mention;concordia::control_cards::next_remind_at;concordia::control_cards::is_proposal_card_source;concordia::http::card_json;concordia::http::card_answer_way;lapilli::json::stringify"
		-P "${PROJECT_SOURCE_DIR}/cmake/CheckWindowless.cmake")
	#DB と時計を呼ぶ端を渡すと、同じ検査が落ちる事
	add_test(NAME concordia.monad.windowless_refuses COMMAND "${CMAKE_COMMAND}" "-DNM=${CMAKE_NM}" "-DOBJECTS=$<TARGET_OBJECTS:concordia_reminder_trial>" -DALLOW=
		-P "${PROJECT_SOURCE_DIR}/cmake/CheckWindowless.cmake")
	set_tests_properties(concordia.monad.windowless_refuses PROPERTIES WILL_FAIL TRUE)
endif()

option(CONCORDIA_NATIVE_BENCH "Build the measurements of the trials" OFF)
if(CONCORDIA_NATIVE_BENCH)
	add_executable(concordia_bench_reminder "${PROJECT_SOURCE_DIR}/bench/reminder_bench.cpp")
	target_link_libraries(concordia_bench_reminder PRIVATE concordia_reminder_trial)
	concordia_configure_target(concordia_bench_reminder)
	target_link_options(concordia_bench_reminder PRIVATE -Wl,--wrap=sqlite3_prepare_v2)
endif()
