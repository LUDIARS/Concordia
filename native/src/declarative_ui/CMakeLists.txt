# Cc 自身の画面を、宣言 (リポの根の monad/) から描いて出す所。説明: spec/feature/declarative-ui.md。
include("${PROJECT_SOURCE_DIR}/cmake/EmbedText.cmake")
get_filename_component(monad "${PROJECT_SOURCE_DIR}/../monad" ABSOLUTE)
file(GLOB declarations CONFIGURE_DEPENDS "${monad}/screens/*.app.json" "${monad}/screens/*.scene.json" "${monad}/screens/*.part.json")
list(SORT declarations)
concordia_embed_text("${CMAKE_CURRENT_BINARY_DIR}/assets.cpp" NAMESPACE concordia::declarative_ui::assets
	TEXT page_html=${monad}/web/index.html page_script=${monad}/web/page.js declaration_script=${monad}/web/declaration.js screen_script=${monad}/web/screen.js screen_style=${monad}/web/screen.css
		draws_script=${monad}/web/draws.js own_style=${monad}/web/cc.css planned_operations=${monad}/interface/concordia.planned.json
		front_script=${PROJECT_SOURCE_DIR}/examples/custom_frontend/cc-front.js
	JSON_LIST_NAME declarations JSON_LIST ${declarations})

add_library(concordia_declarative_ui STATIC "${CMAKE_CURRENT_BINARY_DIR}/assets.cpp" operations.cpp runtime.cpp service.cpp site.cpp)
target_include_directories(concordia_declarative_ui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(concordia_declarative_ui PUBLIC concordia_core concordia_custom_frontend Lapilli::crypto)
concordia_configure_target(concordia_declarative_ui)

if(CONCORDIA_NATIVE_TESTS)
	foreach(name IN ITEMS operations service)
		add_executable(concordia_test_declarative_ui_${name} "${PROJECT_SOURCE_DIR}/tests/declarative_ui/${name}_test.cpp")
		target_link_libraries(concordia_test_declarative_ui_${name} PRIVATE concordia_declarative_ui Lapilli::test_main)
		target_include_directories(concordia_test_declarative_ui_${name} PRIVATE "${PROJECT_SOURCE_DIR}/tests")
		concordia_configure_test(concordia_test_declarative_ui_${name})
		concordia_place_runtime_dlls(concordia_test_declarative_ui_${name})
		add_test(NAME concordia.declarative_ui.${name} COMMAND concordia_test_declarative_ui_${name})
	endforeach()
	target_compile_definitions(concordia_test_declarative_ui_operations PRIVATE CONCORDIA_MONAD_DIR="${monad}")
	#宣言の全体の検査 (形・宣言どうし・必須パーツ・画面ごとの IN/OUT・今ある画面の数え落とし)。Node があれば回す。無くても、C++ の側の検査は上で回る
	find_program(CONCORDIA_NODE node)
	if(CONCORDIA_NODE)
		add_test(NAME concordia.declarative_ui.declarations COMMAND "${CONCORDIA_NODE}" "${monad}/tools/build.mjs")
		#本物の Cc の答えが、書いた形に合うか。見本の行を SQLite に直に書くので、node:sqlite のある版だけ
		execute_process(COMMAND "${CONCORDIA_NODE}" -e "import('node:sqlite')" RESULT_VARIABLE without_sqlite OUTPUT_QUIET ERROR_QUIET)
		if(without_sqlite EQUAL 0)
			foreach(name IN ITEMS base control review talk org settings)
				add_test(NAME concordia.declarative_ui.answers_${name} COMMAND "${CONCORDIA_NODE}" "${monad}/tests/answers.mjs" --concordia "$<TARGET_FILE:concordia>" --group ${name})
			endforeach()
		endif()
	endif()
endif()
