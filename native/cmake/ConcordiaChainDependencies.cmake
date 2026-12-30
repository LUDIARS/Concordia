# サービス間の通信 (Celeritas) と、それが使う物。版は commit で固定する。
#   - Lorica: Celeritas は契約つきの Lorica が要る。Lapilli が固定している版には無いので、Lapilli より先に取り込む (Lapilli は、あるターゲットを使う)
#   - Portus: 相手を確かめる部品 (service_trust・service_session) が入った版。Celeritas が固定している版と同じ
#   - Celeritas: wire v4 (前の版とはつながらない)。同じ PC では管 (名前付きパイプか AF_UNIX)、別の PC とは wss。上の Portus と OpenSSL を取り込む
# FETCHCONTENT_SOURCE_DIR_LORICA / _CELERITAS / _PORTUS で手元の写しを指せる。
include_guard(GLOBAL)
include(FetchContent)

macro(concordia_provide_lorica)
	if(NOT TARGET Lorica::boundary)
		set(LORICA_BUILD_PROTECTION OFF CACHE BOOL "" FORCE)
		set(LORICA_BUILD_CONTRACTS ON CACHE BOOL "" FORCE)
		set(LORICA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
		FetchContent_Declare(lorica
			GIT_REPOSITORY https://github.com/LUDIARS/Lorica.git
			GIT_TAG bf6e494bb709b9c567e1f73c40968e35553dffe1)
		FetchContent_MakeAvailable(lorica)
	endif()
	# MSVC 19.52 以降: /std:c++latest でなく /std:c++23 (Celeritas と同じ指定にそろえる)
	lorica_use_iso_cxx23()
endmacro()

macro(concordia_provide_celeritas)
	set(CELERITAS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
	set(CELERITAS_BUILD_BENCH OFF CACHE BOOL "" FORCE)
	set(PORTUS_BUILD_WEB OFF CACHE BOOL "" FORCE)
	FetchContent_Declare(portus
		GIT_REPOSITORY https://github.com/LUDIARS/Portus.git
		GIT_TAG 32659970a4f9f148aab6de10033bbf2ea40adcc7
		SOURCE_SUBDIR cpp)
	FetchContent_Declare(celeritas
		GIT_REPOSITORY https://github.com/LUDIARS/Celeritas.git
		GIT_TAG 5d125355e3b22c751a99a2fb29b551ed59417d58)
	FetchContent_MakeAvailable(celeritas)
endmacro()

# Windows には rpath が無い。Lorica の契約の実行時 (DLL) を、実行ファイルの隣に置く。無いと、窓を出して起動の時点で止まる
function(concordia_place_runtime_dlls target)
	if(WIN32)
		add_custom_command(TARGET ${target} POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:${target}> $<TARGET_FILE_DIR:${target}>
			COMMAND_EXPAND_LISTS)
	endif()
endfunction()
