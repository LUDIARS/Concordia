# 公開の 443 でつなぐ道。説明: spec/feature/worker-gate.md。
# 包みと署名 (wire) は管制と子の両方、ほかは管制だけが使う。
add_library(concordia_gate_wire STATIC wire.cpp)
target_include_directories(concordia_gate_wire PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
find_package(OpenSSL 3 REQUIRED)
target_link_libraries(concordia_gate_wire PUBLIC Lapilli::core Lapilli::crypto PRIVATE OpenSSL::Crypto)
concordia_configure_target(concordia_gate_wire)

add_library(concordia_worker_gate STATIC assignments.cpp config.cpp gate.cpp runtime.cpp)
target_link_libraries(concordia_worker_gate PUBLIC concordia_gate_wire concordia_chain Lapilli::net)
concordia_configure_target(concordia_worker_gate)
