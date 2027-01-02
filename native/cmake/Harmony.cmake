# 調和の宣言から、直につないだ C++ を作る (tools/harmony/harmony_gen.cpp)。宣言が誤っていれば、ここで組み立てが止まる。
#   concordia_harmony(<target> <宣言>…)   target から "<名前>.harmony.hpp" を読めるようにする
function(concordia_harmony target)
	foreach(source IN LISTS ARGN)
		get_filename_component(name "${source}" NAME_WE)
		set(made "${CMAKE_CURRENT_BINARY_DIR}/harmony/${name}.harmony.hpp")
		add_custom_command(OUTPUT "${made}" COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/harmony"
			COMMAND concordia_harmony_gen "${source}" "${made}" DEPENDS concordia_harmony_gen "${source}" VERBATIM)
		target_sources(${target} PRIVATE "${made}")
	endforeach()
	target_include_directories(${target} PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/harmony")
endfunction()
