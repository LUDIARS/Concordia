// Domain: runtime-orchestration
// 採用した提案を、今ある組織の辞書 (決定 69) へ書くつなぎ。辞書の形が変わったら、ここだけを直す。
//   skill   各自へ配る辞書 (dictionary/sharing) の次の版。版は中身の SHA-256 で、配る一覧の sha256 と同じ
//   rule    運用ルール (表 rules) の instructions を直し、版を 1 つ進める。版は revision。無いルールは、切ったままの案として作る
//   memory  表 org_shared_memories (dictionary/memories)。版は中身の SHA-256
//   inject  差し込みの文。Cc が初めから持つ文は dictionary/inject_editor の次の版、それ以外は配る辞書の次の版。版は中身の SHA-256
// Thread-safety: thread-safe (org::Store が守る)。同じ辞書へ同時に書く提案は ProposalReview が 1 つずつにする。
#pragma once
#include "nexus/dictionary_port.hpp"
#include "org/store.hpp"

namespace concordia::app {

class ProposalDictionary final : public nexus::DictionaryPort {
public:
	//memories には ensure_memories_schema 済みの接続、sharing には app::open_sharing_store の物を渡す
	ProposalDictionary(org::Store& dictionary, org::Store& memories, org::Store& sharing, org::Clock clock)
		: dictionary_(dictionary), memories_(memories), sharing_(sharing), clock_(std::move(clock)) {}

	[[nodiscard]] bool supports(const std::string& kind) const override { return kind == "skill" || kind == "rule" || kind == "memory" || kind == "inject"; }
	std::optional<nexus::DictionaryEntry> current(const std::string& kind, const std::string& key) override;
	nexus::DictionaryWriteResult write(const nexus::DictionaryWrite& change) override;

private:
	nexus::DictionaryWriteResult write_shared(const nexus::DictionaryWrite& change);	//skill と inject
	nexus::DictionaryWriteResult write_builtin_inject(const nexus::DictionaryWrite& change);
	nexus::DictionaryWriteResult write_rule(const nexus::DictionaryWrite& change);
	org::Store& dictionary_;
	org::Store& memories_;
	org::Store& sharing_;
	org::Clock clock_;
};

} // namespace concordia::app
