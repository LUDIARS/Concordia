// Domain: configuration
// 動作モードの判定 (operating-modes §3 CC-MODE-INV-01〜04)
#include "config/mode.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::config;

namespace {

ModeErrorCode error_of(const MapEnv& env) {
	try {
		resolve_mode(env);
	} catch (const ModeError& error) {
		return error.code();
	}
	throw lapilli::test::Failure("resolve_mode did not throw");
}

} // namespace

LAPILLI_TEST("CONCORDIA_MODE がなければ起動しない (既定値なし)") {
	LAPILLI_CHECK(error_of(MapEnv{}) == ModeErrorCode::mode_missing);
	LAPILLI_CHECK(error_of(MapEnv({{"CONCORDIA_MODE", "  "}})) == ModeErrorCode::mode_missing);
}

LAPILLI_TEST("solo / org 以外は拒む") {
	LAPILLI_CHECK(error_of(MapEnv({{"CONCORDIA_MODE", "personal"}})) == ModeErrorCode::mode_invalid);
	LAPILLI_CHECK(error_of(MapEnv({{"CONCORDIA_MODE", "ORG"}})) == ModeErrorCode::mode_invalid);
}

LAPILLI_TEST("org はそのまま通る") {
	const auto decision = resolve_mode(MapEnv({{"CONCORDIA_MODE", "org"}, {"CONCORDIA_FEDERATION_URL", "x"}}));
	LAPILLI_CHECK(decision.mode == Mode::org);
	LAPILLI_CHECK(!decision.owner_cernere_user_id.has_value());
}

LAPILLI_TEST("CONCORDIA_GEN5_MODE は CONCORDIA_MODE と同じ値であること") {
	LAPILLI_CHECK(error_of(MapEnv({{"CONCORDIA_MODE", "org"}, {"CONCORDIA_GEN5_MODE", "solo"}})) == ModeErrorCode::gen5_mode_mismatch);
	const auto ok = resolve_mode(MapEnv({{"CONCORDIA_MODE", "org"}, {"CONCORDIA_GEN5_MODE", "org"}}));
	LAPILLI_CHECK(ok.mode == Mode::org);
}

LAPILLI_TEST("solo は組織の機能の env を拒み、名前だけをすべて挙げる") {
	MapEnv env({{"CONCORDIA_MODE", "solo"}, {"CONCORDIA_OWNER_CR_USER_ID", "u1"},
		{"CONCORDIA_CONSULT_TOKEN", "secret-value"}, {"CONCORDIA_FEDERATION_URL", "x"}});
	try {
		resolve_mode(env);
		throw lapilli::test::Failure("expected throw");
	} catch (const ModeError& error) {
		LAPILLI_CHECK(error.code() == ModeErrorCode::solo_org_env);
		const std::string message = error.what();
		LAPILLI_CHECK(message.find("CONCORDIA_CONSULT_TOKEN") != std::string::npos);
		LAPILLI_CHECK(message.find("CONCORDIA_FEDERATION_URL") != std::string::npos);
		LAPILLI_CHECK(message.find("secret-value") == std::string::npos);
	}
}

LAPILLI_TEST("solo の空の組織 env は入っていないものとして扱う") {
	const auto decision = resolve_mode(MapEnv({{"CONCORDIA_MODE", "solo"}, {"CONCORDIA_OWNER_CR_USER_ID", "u1"},
		{"CONCORDIA_SUBSIDIARY_ID", ""}}));
	LAPILLI_CHECK(decision.mode == Mode::solo);
}

LAPILLI_TEST("solo は持ち主が要る") {
	LAPILLI_CHECK(error_of(MapEnv({{"CONCORDIA_MODE", "solo"}})) == ModeErrorCode::solo_owner_missing);
	const auto decision = resolve_mode(MapEnv({{"CONCORDIA_MODE", "solo"}, {"CONCORDIA_OWNER_CR_USER_ID", " u-42 "}}));
	LAPILLI_CHECK(decision.mode == Mode::solo);
	LAPILLI_CHECK_EQ(decision.owner_cernere_user_id.value_or(""), std::string("u-42"));
}
