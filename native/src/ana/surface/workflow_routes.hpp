// Domain: ana-engine
// @spec ワークフローの画面から本物の運営エンジンで動かす / 3. 口
// 画面で作ったワークフローの口 (/v1/ana/workflows の下)。設定の workflows が無ければ、どれも 404。
//   読み  GET  /v1/ana/workflows                     一覧と、見ている人ができること
//         GET  /v1/ana/workflows/parts?project=      段に使える機能と役割
//         GET  /v1/ana/workflows/:uid                版の一覧と定義
//   操作  POST /v1/ana/workflows/check               保存せずに、今つながっている物と突き合わせる
//         POST /v1/ana/workflows                     新しい版として保存する (動かし始めない)
//         POST /v1/ana/workflows/:uid/activate       {rev, digest} この版を動かしてよいことにする
//         POST /v1/ana/workflows/:uid/stop           新しい run を受けない
//         GET  /v1/ana/workflows/gates               必須の検査の今の回 (operator)
//         POST /v1/ana/workflows/gates               {project, event} 検査の通知を受ける (operator 本人。受けただけでは始めない)
//         POST /v1/ana/workflows/gates/:attempt/start {facts} 検査を始める (operator 本人。もう始めていれば同じ run)
// 権限は 4 つに分かれる: 保存は workflow-editor、動かす版を決める・止めるのは workflow-publisher、始めるのは operator (POST /v1/ana/runs)、
// 判断に答えるのは、その段に書いた役割。1 人に全部を渡すかは、設定の roles が決める。
#pragma once
#include "ana/surface/answers.hpp"
#include "ana/surface/runtime.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::ana::surface {

//path は /v1/ana の下の節で、先頭は workflows。当たる口が無ければ空
std::optional<Outcome> read_workflows(Runtime& runtime, const Person& person, const std::vector<std::string_view>& path, const std::optional<std::string>& project);
std::function<Outcome(Runtime&, const Person&, const Json&)> workflow_operation(const Runtime& runtime, const std::vector<std::string_view>& path);
//画面で作ったフローを始める要求か。そうなら、登録したプロジェクトと、確かめた版のダイジェストを求める
std::optional<Refusal> workflow_start_problem(Runtime& runtime, const StartRequest& request);

} // namespace concordia::ana::surface
