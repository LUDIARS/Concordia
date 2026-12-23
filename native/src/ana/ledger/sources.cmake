# W03 台帳: 記録の型・永続化の口・SQLite の暫定アダプタ
list(APPEND CONCORDIA_ANA_SOURCES
	ledger/basis_types.cpp
	ledger/ledger.cpp
	ledger/records.cpp
	ledger/sqlite_store.cpp
)
list(APPEND CONCORDIA_ANA_TESTS
	ledger_store
)
