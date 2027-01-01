// Domain: custom-frontend
// 運営エンジンのワークフローの登録 (/v1/ana/workflows) を、個人の画面から使う口。動かす版を決める・止める・始めるのは渡さない。
// Thread-safety: 返す関数は thread-safe。runtime は、使い終わるまで生かす
#pragma once
#include "custom_frontend/reader.hpp"

namespace concordia::ana::surface {
class Runtime;
}

namespace concordia::custom_frontend {

WorkflowPort ana_workflows(ana::surface::Runtime& runtime);

} // namespace concordia::custom_frontend
