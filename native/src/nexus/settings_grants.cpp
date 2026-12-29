// Domain: nexus-intake
// @spec 各自の Nexus の設定を Cc で認める (v1)
#include "nexus/settings_grants.hpp"

#include "shared/unicode.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <set>
#include <utility>

namespace concordia::nexus {

using lapilli::json::Json;

namespace {

constexpr std::size_t kMaxBody = 64 * 1024;
constexpr std::size_t kMaxGrants = 500;
constexpr std::int64_t kMaxOrder = 100'000;
constexpr std::string_view kLimit = "auto_loop.limit";
constexpr std::string_view kCandidates = "models.candidates";
constexpr std::string_view kPins = "models.pins";

//人に見せる順。1 つだけの鍵は single
struct Kind {
	std::string_view key;
	bool single;
};
constexpr std::array<Kind, 11> kKinds = {{{"owner_id", true}, {kLoopEnabled, true}, {"auto_loop.stampede", true}, {kLimit, true}, {"auto_loop.projects", false}, {"auto_loop.categories", false},
	{"curation.scheduled", true}, {"chat.enabled", true}, {kCandidates, false}, {kPins, false}, {"approved_offers", false}}};

std::size_t rank(std::string_view key) {
	return static_cast<std::size_t>(std::find_if(kKinds.begin(), kKinds.end(), [&](const Kind& kind) { return kind.key == key; }) - kKinds.begin());
}
bool is_model(const Grant& grant) { return grant.key == kCandidates || grant.key == kPins; }

//画面で見えない・並びを変える文字。そのまま出すと、人の見た物と違う物を認めさせられる
bool is_invisible(char32_t c) {
	return c < 0x20 || (c >= 0x7F && c < 0xA0) || c == 0xAD || c == 0x34F || c == 0x61C || c == 0x115F || c == 0x1160 || (c >= 0x17B4 && c <= 0x17B5) || (c >= 0x180B && c <= 0x180F) ||
		(c >= 0x200B && c <= 0x200F) || (c >= 0x2028 && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F) || c == 0x3164 || (c >= 0xFE00 && c <= 0xFE0F) || c == 0xFEFF || c == 0xFFA0 ||
		(c >= 0xFFF0 && c <= 0xFFFD) || c >= 0xE0000;
}

//見せるときは、見えない文字を番号にする
std::string shown(const std::string& text) {
	std::string out;
	for (const char32_t c : shared::to_code_points(text)) {
		out += is_invisible(c) ? std::format("〈U+{:04X}〉", static_cast<std::uint32_t>(c)) : shared::from_code_points(std::u32string_view(&c, 1));
	}
	return out;
}

std::string one_line(const Json& object, const std::string& path, const char* key, std::size_t max) {
	auto value = body::text(object, path, key, 1, max);
	if (value.find_first_of("\n\t") != std::string::npos) body::fail(path + "." + key + ": must be one line");
	return value;
}

std::int64_t integer(const Json& object, const std::string& path, const char* key, std::int64_t min, std::int64_t max) {
	const auto it = object.find(key);
	const std::string range = std::to_string(min) + ".." + std::to_string(max);
	if (it == object.end()) body::fail(path + "." + key + ": required");
	const bool too_large = it->is_number_unsigned() && it->get<std::uint64_t>() > static_cast<std::uint64_t>(max);
	if (!it->is_number_integer() || too_large || it->get<std::int64_t>() < min || it->get<std::int64_t>() > max) body::fail(path + "." + key + ": expected integer " + range);
	return it->get<std::int64_t>();
}

std::string sha256(const Json& object, const std::string& path) {
	auto value = body::text(object, path, "sha256", 64, 64);
	const bool hex = std::all_of(value.begin(), value.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
	if (!hex) body::fail(path + ".sha256: expected 64 lower-case hex digits");
	return value;
}

//値を、欄の順をそろえて読み直す
Json read_value(const Json& item, const std::string& path, const std::string& key) {
	if (!item.contains("value")) body::fail(path + ".value: required");
	const auto& value = item.at("value");
	const auto at = path + ".value";
	if (key == "owner_id") return body::token(item, path, "value", 200);
	if (key == "auto_loop.projects" || key == "auto_loop.categories") return one_line(item, path, "value", 200);
	if (key == kLimit) return integer(item, path, "value", 2, 32);
	if (key == kCandidates) {
		body::strict(value, at, {"provider", "modelId", "sortOrder"});
		return {{"provider", body::token(value, at, "provider", 100)}, {"modelId", body::token(value, at, "modelId", 200)}, {"sortOrder", integer(value, at, "sortOrder", -kMaxOrder, kMaxOrder)}};
	}
	if (key == kPins) {
		body::strict(value, at, {"family", "role", "modelId"});
		return {{"family", body::token(value, at, "family", 100)}, {"role", body::token(value, at, "role", 100)}, {"modelId", body::token(value, at, "modelId", 200)}};
	}
	if (key == "approved_offers") {
		body::strict(value, at, {"site", "kind", "name", "version", "sha256"});
		return {{"site", body::token(value, at, "site", 100)}, {"kind", body::token(value, at, "kind", 40)}, {"name", body::token(value, at, "name", 100)},
			{"version", integer(value, at, "version", 1, 1'000'000'000)}, {"sha256", sha256(value, at)}};
	}
	//残りは ON の許し。OFF は載せない決まり
	if (!body::boolean(item, path, "value")) body::fail(path + ".value: must be true (leave the grant out when it is off)");
	return true;
}

//同じ所を 2 通りに決める許し (同じ候補の 2 つの順、同じ役の 2 つのモデル) を見つける名前
std::string slot_of(const Grant& grant, bool single) {
	const auto part = [&](const char* name) { return grant.value.at(name).get<std::string>(); };
	if (single) return grant.key;
	if (grant.key == kCandidates) return grant.key + " " + part("provider") + " " + part("modelId");
	if (grant.key == kPins) return grant.key + " " + part("family") + " " + part("role");
	return lapilli::json::stringify(grant.to_json());
}

Grants read_grants(const Json& rows, const std::string& top) {
	Grants out;
	std::set<std::string> slots;
	for (std::size_t i = 0; i < rows.size(); ++i) {
		const auto path = top + "[" + std::to_string(i) + "]";
		body::strict(rows[i], path, {"key", "value"});
		auto key = body::token(rows[i], path, "key", 64);
		const auto kind = rank(key);
		if (kind == kKinds.size()) body::fail(path + ".key: unexpected value");
		Grant grant{key, read_value(rows[i], path, key)};
		if (!slots.insert(slot_of(grant, kKinds[kind].single)).second) body::fail(path + ": duplicated");
		auto id = lapilli::json::stringify(grant.to_json());
		out.emplace(std::move(id), std::move(grant));
	}
	return out;
}

const Grant* limit_of(const Grants& grants) {
	const auto it = std::find_if(grants.begin(), grants.end(), [](const auto& entry) { return entry.second.key == kLimit; });
	return it == grants.end() ? nullptr : &it->second;
}
std::int64_t limit_value(const Grants& grants) {
	const auto* limit = limit_of(grants);
	return limit ? limit->value.get<std::int64_t>() : 1;
}

bool adds_models(const Grants& approved, const Grants& received) {
	return std::any_of(received.begin(), received.end(), [&](const auto& entry) { return is_model(entry.second) && !approved.contains(entry.first); });
}

std::string quoted(const Json& value) { return "「" + shown(value.get<std::string>()) + "」"; }

std::string line_of(const Grant& grant) {
	const auto& key = grant.key;
	const auto& value = grant.value;
	const auto number = [&](const char* name) { return std::to_string(value.at(name).get<std::int64_t>()); };
	if (key == "owner_id") return "この Nexus の持ち主の Actio の利用者を" + quoted(value) + "とする";
	if (key == kLoopEnabled) return "オートループを動かす (選んだ作業を、聞かずに自動で始める)";
	if (key == "auto_loop.stampede") return "スタンピードモードを使う (対象を絞らず、未着手の作業をまとめて始める)";
	if (key == kLimit) return "オートループで同時に進める作業を " + std::to_string(value.get<std::int64_t>()) + " 件までにする";
	if (key == "auto_loop.projects") return "オートループの対象に、プロジェクト" + quoted(value) + "を入れる";
	if (key == "auto_loop.categories") return "オートループの対象に、Actio のカテゴリ" + quoted(value) + "を入れる";
	if (key == "curation.scheduled") return "メモリとスキルの整理を、決まった時刻に自動で動かす";
	if (key == "chat.enabled") return "動いているセッションに、Cc の Web の画面から話しかけられるようにする";
	if (key == kCandidates) return "使ってよいモデルに、" + quoted(value.at("provider")) + "の" + quoted(value.at("modelId")) + "を入れる (並び順 " + number("sortOrder") + ")";
	if (key == kPins) return quoted(value.at("family")) + "の役" + quoted(value.at("role")) + "のモデルを、" + quoted(value.at("modelId")) + "に決める";
	return "配布物" + quoted(value.at("name")) + "の版 " + number("version") + " を、この PC に入れる (種類" + quoted(value.at("kind")) + "、配った拠点" + quoted(value.at("site")) + "、SHA-256 " +
		value.at("sha256").get<std::string>() + ")";
}

} // namespace

Parsed<Grants> parse_settings_report(std::string_view text) {
	try {
		const auto root = body::parse(text, kMaxBody);
		body::strict(root, "body", {"schemaVersion", "grants"});
		body::schema_version(root, "body");
		return {read_grants(body::array(root, "body", "grants", kMaxGrants), "body.grants"), {}};
	} catch (const body::Invalid& invalid) {
		return {std::nullopt, invalid.message};
	}
}

Grants stored_grants(std::string_view text) {
	try {
		const auto rows = body::parse(text, kMaxBody * 4);
		if (rows.is_array()) return read_grants(rows, "stored");
	} catch (const body::Invalid&) {
		//今の版で読めない控えは、認めていない物として扱う
	}
	return {};
}

Json grants_json(const Grants& grants) {
	Json out = Json::array();
	for (const auto& [id, grant] : grants) out.push_back(grant.to_json());
	return out;
}

Grants tightened(const Grants& approved, const Grants& received) {
	const bool keep_models = adds_models(approved, received);
	Grants out;
	for (const auto& entry : approved) {
		if (entry.second.key == kLimit) continue;
		if (received.contains(entry.first) || (keep_models && is_model(entry.second))) out.insert(entry);
	}
	//枠は小さい方。1 は「載せない」と同じ
	const auto limit = std::min(limit_value(approved), limit_value(received));
	for (const auto* side : {&approved, &received}) {
		const auto it = std::find_if(side->begin(), side->end(), [&](const auto& entry) { return entry.second.key == kLimit && entry.second.value == limit; });
		if (limit > 1 && it != side->end()) out.insert(*it);
	}
	return out;
}

Grants loosening(const Grants& approved, const Grants& received) {
	Grants out;
	for (const auto& entry : received) {
		const bool fits = entry.second.key == kLimit ? entry.second.value.get<std::int64_t>() <= limit_value(approved) : approved.contains(entry.first);
		if (!fits) out.insert(entry);
	}
	return out;
}

Grants replaced_models(const Grants& approved, const Grants& received) {
	Grants out;
	for (const auto& entry : approved) {
		if (is_model(entry.second) && !received.contains(entry.first)) out.insert(entry);
	}
	return out;
}

bool allows(const Grants& grants, std::string_view key) {
	return std::any_of(grants.begin(), grants.end(), [&](const auto& entry) { return entry.second.key == key && entry.second.value == Json(true); });
}

std::vector<std::string> describe(const Grants& grants) {
	std::vector<const Grant*> sorted;
	for (const auto& [id, grant] : grants) sorted.push_back(&grant);
	std::stable_sort(sorted.begin(), sorted.end(), [](const Grant* a, const Grant* b) { return rank(a->key) < rank(b->key); });
	std::vector<std::string> out;
	for (const auto* grant : sorted) out.push_back(line_of(*grant));
	return out;
}

} // namespace concordia::nexus
