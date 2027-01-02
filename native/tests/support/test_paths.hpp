// Domain: tooling
#pragma once

// 期待値の置き場などは CMake が絶対パスで渡す。静的解析 (praesidium.json) のようにビルドの外で読むときは、リポの根からの場所にする

#ifndef CONCORDIA_PARITY_DIR
#define CONCORDIA_PARITY_DIR "native/parity/fixtures"
#endif
#ifndef CONCORDIA_ANA_FIXTURE_DIR
#define CONCORDIA_ANA_FIXTURE_DIR "native/tests/ana/fixtures"
#endif
#ifndef CONCORDIA_FAKE_GH
#define CONCORDIA_FAKE_GH "concordia_fake_gh"
#endif
#ifndef CONCORDIA_MONAD_DIR
#define CONCORDIA_MONAD_DIR "monad"
#endif
