# W02・W04・W06 運営エンジン: run の進行・判断・送信と照会・取消・復旧
list(APPEND CONCORDIA_ANA_SOURCES
	engine/decide.cpp
	engine/dispatch.cpp
	engine/engine.cpp
)
list(APPEND CONCORDIA_ANA_TESTS
	engine_run
	engine_recovery
	# 独立の受入 (QA)。入力は tests/ana/acceptance/
	acceptance_decision
	acceptance_approval
	acceptance_recovery
	acceptance_cancel
	acceptance_sweep
	acceptance_contradiction
	acceptance_work
	acceptance_storm
)
