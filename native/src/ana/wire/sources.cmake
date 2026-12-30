# 新しいサービス間通信: フレーム・番号の割り当て・TLS 1.3 の相互認証・提供者の口と受け口
list(APPEND CONCORDIA_ANA_SOURCES
	wire/frame.cpp
	wire/registry.cpp
	wire/envelope.cpp
	wire/tls_setup.cpp
	wire/link.cpp
	wire/tls_client.cpp
	wire/tls_server.cpp
	wire/wire_provider.cpp
)
list(APPEND CONCORDIA_ANA_TESTS
	wire_frame
	wire_registry
	wire_tls
	wire_calls
	wire_limits
)
