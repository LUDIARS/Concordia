# W01 共通契約: 型・状態と遷移・カタログ・フロー定義・メッセージ・決定的 CBOR (I/O を持たない)
list(APPEND CONCORDIA_ANA_SOURCES
	contract/primitives.cpp
	contract/state.cpp
	contract/cbor.cpp
	contract/catalog.cpp
	contract/flow.cpp
	contract/messages.cpp
)
list(APPEND CONCORDIA_ANA_TESTS
	contract_primitives
	contract_state
	contract_cbor
	contract_catalog
	contract_flow
	contract_messages
)
