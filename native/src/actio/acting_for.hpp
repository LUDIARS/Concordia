// Domain: taskflow
// Actio への書き込みに「だれの指示か」を付ける (TS 版 src/taskflow/actio-acting-for.ts の写し、Actio AT-CC-ACTING-FOR)。
// ActingForScope を置いた糸の中の Actio 書き込み (ローカルの持ち主の POST / PATCH) に
// x-actio-acting-for: <platform>:<userId> が付く。指示者が無い・userId の形が合わなければ付けない。
// TS 版は AsyncLocalStorage。C++ 版は同期の呼び出しなので thread_local の入れ子の範囲で持つ。
// Gen5 の送り手は指示者を置かない (TS 版と同じ)。
#pragma once
#include <lapilli/http/common.hpp>

#include <optional>
#include <string>

namespace concordia::actio {

inline constexpr const char* kActingForHeader = "x-actio-acting-for";

struct Requester {
	std::string platform;
	std::string user_id;
};

//この糸で、範囲を抜けるまで指示者を置く (nullopt は「指示者なし」で外の指示者を隠す。TS 版 withActingFor(null, …) と同じ)
class ActingForScope {
public:
	explicit ActingForScope(std::optional<Requester> requester);
	~ActingForScope();
	ActingForScope(const ActingForScope&) = delete;
	ActingForScope& operator=(const ActingForScope&) = delete;

private:
	std::optional<Requester> previous_;
	bool had_previous_ = false;
};

//いまの指示者のヘッダ (無ければ空)
lapilli::http::Headers acting_for_headers();

} // namespace concordia::actio
