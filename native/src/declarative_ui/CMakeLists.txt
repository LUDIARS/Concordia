# Cc 自身の画面を、宣言 (native/ui) から描いて出す所。説明: spec/feature/declarative-ui.md。
include("${PROJECT_SOURCE_DIR}/cmake/EmbedText.cmake")
set(ui "${PROJECT_SOURCE_DIR}/ui")
file(GLOB declarations CONFIGURE_DEPENDS "${ui}/*.app.json" "${ui}/*.scene.json" "${ui}/*.part.json")
list(SORT declarations)
concordia_embed_text("${CMAKE_CURRENT_BINARY_DIR}/assets.cpp" NAMESPACE concordia::declarative_ui::assets
	TEXT page_html=${ui}/web/index.html page_script=${ui}/web/page.js declaration_script=${ui}/web/declaration.js screen_script=${ui}/web/screen.js screen_style=${ui}/web/screen.css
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
	target_compile_definitions(concordia_test_declarative_ui_operations PRIVATE CONCORDIA_UI_DIR="${PROJECT_SOURCE_DIR}/ui")
	#宣言の全体の検査 (JSON Schema・宣言どうし・操作の一覧・必須パーツ)。Node があれば回す。無くても、C++ の側の検査は上で回る
	find_program(CONCORDIA_NODE node)
	if(CONCORDIA_NODE)
		add_test(NAME concordia.declarative_ui.declarations COMMAND "${CONCORDIA_NODE}" "${ui}/web/check.mjs" "${ui}" --own)
	endif()
endif()
