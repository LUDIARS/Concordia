# 公開の 443 でつなぐ道。説明: spec/feature/worker-gate.md。
# 共通の形 (wire) は管制と子の両方、ほかは管制だけが使う。
add_library(concordia_gate_wire STATIC wire.cpp)
target_include_directories(concordia_gate_wire PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(concordia_gate_wire PUBLIC Lapilli::core)
concordia_configure_target(concordia_gate_wire)

add_library(concordia_worker_gate STATIC config.cpp gate.cpp runtime.cpp token_requests.cpp tokens.cpp)
target_link_libraries(concordia_worker_gate PUBLIC concordia_gate_wire concordia_chain Lapilli::crypto Lapilli::net)
concordia_configure_target(concordia_worker_gate)
