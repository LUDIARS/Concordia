# 画面で作ったワークフローの版と、動かす版の登録
list(APPEND CONCORDIA_ANA_SOURCES
	workflows/book.cpp
	workflows/gates.cpp
)
list(APPEND CONCORDIA_ANA_TESTS
	workflow_book
	workflow_gates
	required_gate
)
