# 各環境に置く子の Cc (concordia-worker)。説明: spec/feature/execution-worker.md。
# 管制の concordia はこのライブラリを使わず、届ける 1 組にも入れない。
add_library(concordia_worker STATIC
	capabilities.cpp
	config.cpp
	desk.cpp
	door.cpp
	door_posix.cpp
	door_windows.cpp
	gate_control.cpp
	gate_socket.cpp
	reads.cpp
	relay_control.cpp
	reports.cpp
	reviews.cpp
	revisor_reader.cpp
	store.cpp
)
target_include_directories(concordia_worker PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(concordia_worker PUBLIC concordia_chain concordia_gate_wire Lapilli::net PRIVATE concordia_core lapilli_boost)
concordia_configure_target(concordia_worker)

add_executable(concordia-worker main.cpp)
target_link_libraries(concordia-worker PRIVATE concordia_worker)
concordia_configure_target(concordia-worker)
concordia_place_runtime_dlls(concordia-worker)

if(UNIX)
	set_target_properties(concordia-worker PROPERTIES INSTALL_RPATH "$ORIGIN")
endif()
install(TARGETS concordia-worker RUNTIME DESTINATION . COMPONENT worker-package)
if(WIN32)
	install(DIRECTORY "$<TARGET_FILE_DIR:concordia-worker>/" DESTINATION . COMPONENT worker-package FILES_MATCHING PATTERN "*.dll")
else()
	install(TARGETS lorica_contracts LIBRARY DESTINATION . COMPONENT worker-package NAMELINK_SKIP)
endif()

if(CONCORDIA_NATIVE_TESTS)
	find_package(OpenSSL 3 REQUIRED)
	foreach(name desk door reads reports reviews)
		add_executable(concordia_test_worker_${name} "${PROJECT_SOURCE_DIR}/tests/worker/${name}_test.cpp")
		target_link_libraries(concordia_test_worker_${name} PRIVATE concordia_worker Lapilli::test_main)
		target_include_directories(concordia_test_worker_${name} PRIVATE "${PROJECT_SOURCE_DIR}/tests")
		concordia_configure_test(concordia_test_worker_${name})
		concordia_place_runtime_dlls(concordia_test_worker_${name})
		add_test(NAME concordia.worker.${name} COMMAND concordia_test_worker_${name})
	endforeach()
	#管制の側と本物の接続でつなぐ
	add_executable(concordia_test_chain_run_relay "${PROJECT_SOURCE_DIR}/tests/chain/run_relay_test.cpp")
	target_link_libraries(concordia_test_chain_run_relay PRIVATE concordia_worker Lapilli::test_main OpenSSL::Crypto)
	target_include_directories(concordia_test_chain_run_relay PRIVATE "${PROJECT_SOURCE_DIR}/tests")
	concordia_configure_test(concordia_test_chain_run_relay)
	concordia_place_runtime_dlls(concordia_test_chain_run_relay)
	add_test(NAME concordia.chain.run_relay COMMAND concordia_test_chain_run_relay)
	#公開の道。管制の口と子の道をつなぐ
	add_executable(concordia_test_worker_gate "${PROJECT_SOURCE_DIR}/tests/worker_gate/gate_test.cpp")
	target_link_libraries(concordia_test_worker_gate PRIVATE concordia_worker concordia_worker_gate Lapilli::test_main)
	target_include_directories(concordia_test_worker_gate PRIVATE "${PROJECT_SOURCE_DIR}/tests")
	concordia_configure_test(concordia_test_worker_gate)
	concordia_place_runtime_dlls(concordia_test_worker_gate)
	add_test(NAME concordia.worker.gate COMMAND concordia_test_worker_gate)
	#管制と子の実行ファイルに、相手の部品が入っていないこと
	add_test(NAME concordia.worker.separate COMMAND "${CMAKE_COMMAND}" -DPARENT=$<TARGET_FILE:concordia> -DWORKER=$<TARGET_FILE:concordia-worker> -DBUILD=${CMAKE_BINARY_DIR} -DCONFIG=$<CONFIG>
		-P "${PROJECT_SOURCE_DIR}/tests/worker/separate.cmake")
endif()
