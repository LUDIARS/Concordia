# 外から届く入力を読む所に、でたらめな入力を流す。
#   fuzz_corpus_<target>  corpus/<target>/ の全部を 1 度ずつ流す。どのコンパイラでも CTest で回す
#   fuzz_<target>         libFuzzer の本番。CONCORDIA_NATIVE_FUZZ=ON のとき、clang でだけ作る
# 落ちた入力は corpus/<target>/ に足す。
function(concordia_add_fuzz target source library)
	if(CONCORDIA_NATIVE_TESTS)
		add_executable(concordia_fuzz_corpus_${target} ${source} corpus_main.cpp)
		target_include_directories(concordia_fuzz_corpus_${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
		target_link_libraries(concordia_fuzz_corpus_${target} PRIVATE ${library})
		concordia_configure_target(concordia_fuzz_corpus_${target})
		add_test(NAME concordia.fuzz_corpus_${target}
			COMMAND concordia_fuzz_corpus_${target} "${CMAKE_CURRENT_SOURCE_DIR}/corpus/${target}")
		set_tests_properties(concordia.fuzz_corpus_${target} PROPERTIES LABELS sanitize)
	endif()
	if(CONCORDIA_NATIVE_FUZZ)
		add_executable(concordia_fuzz_${target} ${source})
		target_include_directories(concordia_fuzz_${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
		target_link_libraries(concordia_fuzz_${target} PRIVATE ${library})
		target_link_options(concordia_fuzz_${target} PRIVATE -fsanitize=fuzzer)
		concordia_configure_target(concordia_fuzz_${target})
	endif()
endfunction()

if(CONCORDIA_NATIVE_FUZZ AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
	message(FATAL_ERROR "CONCORDIA_NATIVE_FUZZ needs clang")
endif()

concordia_add_fuzz(protocol federation/fuzz_protocol.cpp concordia_core)
concordia_add_fuzz(hub_reader hub/fuzz_hub_reader.cpp concordia_core)
concordia_add_fuzz(link_reader discussion/fuzz_link_reader.cpp concordia_core)
concordia_add_fuzz(cbor ana/fuzz_cbor.cpp concordia_ana)
concordia_add_fuzz(frame ana/fuzz_frame.cpp concordia_ana)
