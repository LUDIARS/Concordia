// Domain: nexus-intake
// 提案を人が見て、採用か却下を決める所 (計画の決定 71)。辞書へは DictionaryPort だけを通して書く。
//   - 元の版が今の辞書と違えば「古い版への提案」で、そのままは採用できない (Nexus が今の版から作り直して、新しい提案を送る)
//   - もう辞書が同じ中身なら、版を増やさずに採用済みにする (書いた後に落ちたときのやり直しも、これで二重にならない)
// Thread-safety: thread-safe (決める操作は mutex で 1 つずつ。表と辞書は自分で守る)。
#pragma once
#include "nexus/change_proposals.hpp"
#include "nexus/dictionary_port.hpp"

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>

namespace concordia::nexus {

class ProposalReview {
public:
	using Json = lapilli::json::Json;

	ProposalReview(ProposalStore& store, DictionaryPort& dictionary) : store_(store), dictionary_(dictionary) {}

	struct Outcome {
		int status = 200;
		Json body;	//断ったときは {error, …}
	};
	//中身を除いた 1 行 (一覧)。outdated と blockedBy は今の辞書と比べて決める
	Json summary_json(const ProposalRow& row);
	//中身・今の辞書の中身・行ごとの差分つき
	Json detail_json(const ProposalRow& row);
	Outcome accept(const std::string& id, const std::string& actor, const std::optional<std::string>& note, std::int64_t now_ms);
	Outcome reject(const std::string& id, const std::string& actor, const std::string& reason, std::int64_t now_ms);

private:
	Outcome decided(const std::string& id);
	std::mutex mutex_;
	ProposalStore& store_;
	DictionaryPort& dictionary_;
};

//Nexus が受け取る結果 1 件
lapilli::json::Json proposal_result_json(const ProposalRow& row);

} // namespace concordia::nexus
