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
