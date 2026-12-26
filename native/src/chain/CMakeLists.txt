# サービス間の通信 (AIFormat protocol/service-transport.md) に載せる部分。説明: spec/feature/service-chain.md。
# concordia_core の部品 (SQLite・HTTP・設定) と、運営エンジンの契約の型 (ana/contract) を使う側で、どちらからも参照しない。
add_library(concordia_chain STATIC
	actio_link.cpp
	compute_operations.cpp
	delegation_service.cpp
	execute.cpp
	follower.cpp
	genius_link.cpp
	json_bridge.cpp
	link_config.cpp
	memoria_link.cpp
	operation_ledger.cpp
	revisor_operations.cpp
	runtime.cpp
	screen_chains.cpp
	service_link.cpp
	service_operations.cpp
	single_call.cpp
	work_threads.cpp
)
target_include_directories(concordia_chain PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(concordia_chain PUBLIC concordia_core concordia_ana Celeritas::celeritas)
concordia_configure_target(concordia_chain)

#サービス間の通信の最初の試し (spec/feature/service-link-trial.md)。Concordia の本体とは別の、手で動かす道具
add_library(concordia_link_trial_steps STATIC "${PROJECT_SOURCE_DIR}/tools/link_trial/trial.cpp")
target_include_directories(concordia_link_trial_steps PUBLIC "${PROJECT_SOURCE_DIR}/tools/link_trial")
target_link_libraries(concordia_link_trial_steps PUBLIC concordia_chain)
concordia_configure_target(concordia_link_trial_steps)
add_executable(concordia-link-trial "${PROJECT_SOURCE_DIR}/tools/link_trial/main.cpp")
target_link_libraries(concordia-link-trial PRIVATE concordia_link_trial_steps)
concordia_configure_target(concordia-link-trial)
concordia_place_runtime_dlls(concordia-link-trial)

if(CONCORDIA_NATIVE_TESTS)
	#使い捨ての鍵と、試験の認証局の署名を作る。取り込んだライブラリの中で見つけた分は、ここからは見えない
	find_package(OpenSSL 3 REQUIRED)
	foreach(name compute_operations delegation_service direct_calls follower link link_trial operation_ledger revisor_operations screen_chains service_operations)
		add_executable(concordia_test_chain_${name} "${PROJECT_SOURCE_DIR}/tests/chain/${name}_test.cpp")
		target_link_libraries(concordia_test_chain_${name} PRIVATE concordia_chain Lapilli::test_main OpenSSL::Crypto)
		target_include_directories(concordia_test_chain_${name} PRIVATE "${PROJECT_SOURCE_DIR}/tests")
		concordia_configure_test(concordia_test_chain_${name})
		concordia_place_runtime_dlls(concordia_test_chain_${name})
		add_test(NAME concordia.chain.${name} COMMAND concordia_test_chain_${name})
	endforeach()
	target_link_libraries(concordia_test_chain_screen_chains PRIVATE lapilli_boost)
	target_link_libraries(concordia_test_chain_link_trial PRIVATE concordia_link_trial_steps)
endif()
