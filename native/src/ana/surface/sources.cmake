# W10 と起動の配線: 設定・組み立て・HTTP・管制カード・画面・計測
list(APPEND CONCORDIA_ANA_SOURCES
	surface/config.cpp
	surface/explain.cpp
	surface/runtime.cpp
	surface/cards.cpp
	surface/metrics.cpp
	surface/views.cpp
	surface/page.cpp
	surface/routes.cpp
)
list(APPEND CONCORDIA_ANA_TESTS
	surface_config
	surface_routes
	surface_cards
	surface_metrics
)
