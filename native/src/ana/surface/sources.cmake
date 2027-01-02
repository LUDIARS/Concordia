# W10 と起動の配線: 設定・組み立て・HTTP・管制カード・画面・計測
list(APPEND CONCORDIA_ANA_SOURCES
	surface/config.cpp
	surface/explain.cpp
	surface/runtime.cpp
	surface/cards.cpp
	surface/rows.cpp
	surface/metrics.cpp
	surface/views.cpp
	surface/page.cpp
	surface/routes.cpp
	surface/workflow_routes.cpp
)
list(APPEND CONCORDIA_ANA_TESTS
	surface_config
	surface_routes
	surface_cards
	surface_texts
	surface_metrics
	surface_workflows
)

# 単一ページとして配る。別資源の読み込みやビルド用 JS 実行環境は不要。
function(ana_embed_studio name)
	set(body "")
	foreach(file IN LISTS ARGN)
		set(path "${CMAKE_CURRENT_SOURCE_DIR}/surface/studio/${file}")
		set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
		file(READ "${path}" source)
		if(file MATCHES "[.]json$")
			get_filename_component(symbol "${file}" NAME_WE)
			string(REPLACE "-" "_" symbol "${symbol}")
			string(REGEX REPLACE "\n[ ]*" "" source "${source}")
			set(source "const ${symbol} = ${source};")
		endif()
		# MSVC は 1 つの文字列を 16380 バイトまでしか読めない。行の終わりで分ける
		string(LENGTH "${source}" length)
		while(length GREATER 12000)
			string(SUBSTRING "${source}" 0 12000 head)
			string(FIND "${head}" "\n" cut REVERSE)
			if(cut LESS 0)
				message(FATAL_ERROR "${file}: 12000 バイトより長い行は、画面に埋め込めない")
			endif()
			math(EXPR cut "${cut} + 1")
			string(SUBSTRING "${source}" 0 ${cut} head)
			string(APPEND body "out += R\"STUDIO(${head})STUDIO\";\n")
			string(SUBSTRING "${source}" ${cut} -1 source)
			string(LENGTH "${source}" length)
		endwhile()
		string(APPEND body "out += R\"STUDIO(${source}\n)STUDIO\";\n")
	endforeach()
	file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/studio_${name}.inc" CONTENT "${body}")
endfunction()
ana_embed_studio(style studio.css control.css)
ana_embed_studio(script example.json receipt-total-line.json foundation.json autoplay.json definition.js simulation.js components.js editor.js launch.js lists.js)
# この Cc を読み書きする部分。開いていなければ、画面に入れない
ana_embed_studio(live live_base.js live_editor.js live_ends.js sheets.js control.js live_lists.js)
