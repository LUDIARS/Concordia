# W07 実装ワークの完了証跡: 完了の判定・remote の読取・Revisor の読取と、それを見せる内蔵の提供者 (どれも読むだけ)
list(APPEND CONCORDIA_ANA_SOURCES
	evidence/completion.cpp
	evidence/git_remote.cpp
	evidence/revisor_source.cpp
	evidence/revisor_provider.cpp
)
list(APPEND CONCORDIA_ANA_TESTS
	evidence_completion
	evidence_git
	evidence_revisor
)
