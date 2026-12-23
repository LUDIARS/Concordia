#include "ana/wire/registry.hpp"

#include <algorithm>
#include <charconv>
#include <format>

namespace concordia::ana::wire {

namespace {

constexpr std::int64_t kMinFrameBytes = 1024;
constexpr std::int64_t kMaxFrameBytes = 16 * 1024 * 1024;
constexpr std::size_t kMaxAlpnBytes = 255;
//上位 1 byte は契約の番号。0x00 は transport、0x01 と 0x02 は UX の契約が使っている (AIFormat protocol/README.md)
constexpr std::uint16_t kLastTakenContract = 0x02;

std::optional<std::uint16_t> parse_number(const Json& value) {
	if (!value.is_string()) return std::nullopt;
	const std::string_view text = value.get_ref<const std::string&>();
	if (text.size() != 6 || !text.starts_with("0x")) return std::nullopt;
	std::uint16_t number = 0;
	const char* const end = text.data() + text.size();
	const auto [stop, error] = std::from_chars(text.data() + 2, end, number, 16);
	if (error != std::errc{} || stop != end) return std::nullopt;
	return number;
}

bool is_alpn(std::string_view text) {
	return !text.empty() && text.size() <= kMaxAlpnBytes && std::ranges::all_of(text, [](char c) { return c > ' ' && c < '\x7f'; });
}

template <class K>
std::optional<std::uint16_t> number_in(const std::map<K, std::uint16_t>& table, K key) {
	const auto found = table.find(key);
	if (found == table.end()) return std::nullopt;
	return found->second;
}
template <class K>
std::optional<K> name_in(const std::map<K, std::uint16_t>& table, std::uint16_t number) {
	const auto found = std::ranges::find(table, number, [](const auto& row) { return row.second; });
	if (found == table.end()) return std::nullopt;
	return found->first;
}

//名前 → 番号の map を読み、流用と重複を拒む
template <class K>
void read_numbers(ObjectReader& reader, std::string_view key, std::optional<K> (*parse)(std::string_view), std::map<K, std::uint16_t>& out) {
	const Json* table = reader.member(key);
	if (table == nullptr) return;
	if (!table->is_object()) return reader.fail(key, "map が要る");
	for (const auto& [name, value] : table->items()) {
		const auto id = parse(name);
		if (!id) return reader.fail(key, "知らない名前: " + name);
		if (out.contains(*id)) return reader.fail(key, name + " の番号は固定で、設定に書けない");
		const auto number = parse_number(value);
		if (!number) return reader.fail(key, name + " の番号は \"0x\" と hex 4 桁で書く");
		if ((*number >> 8) <= kLastTakenContract) return reader.fail(key, name + " の " + number_text(*number) + " は他の契約の番号");
		if (name_in(out, *number)) return reader.fail(key, number_text(*number) + " が重複している");
		out.emplace(*id, *number);
	}
}

} // namespace

std::string number_text(std::uint16_t number) { return std::format("0x{:04x}", number); }

std::optional<std::uint16_t> Registry::number_of(Operation value) const { return number_in(operations, value); }
std::optional<std::uint16_t> Registry::number_of(ErrorCode value) const { return number_in(errors, value); }
std::optional<Operation> Registry::operation_of(std::uint16_t number) const { return name_in(operations, number); }
std::optional<ErrorCode> Registry::error_of(std::uint16_t number) const { return name_in(errors, number); }

Checked<Registry> parse_registry(const Json& value) {
	ObjectReader r(value, "wire", {"alpn", "port", "maxFrameBytes", "contractVersion", "operations", "errors"});
	Registry out;
	out.alpn = r.text("alpn");
	if (r.ok() && !is_alpn(out.alpn)) r.fail("alpn", "空白の無い ASCII で 255 bytes まで");
	out.port = static_cast<std::uint16_t>(r.integer("port", 1, 65535));
	out.max_frame_bytes = static_cast<std::uint32_t>(r.integer("maxFrameBytes", kMinFrameBytes, kMaxFrameBytes));
	out.contract_version = static_cast<std::uint16_t>(r.integer("contractVersion", 1, 65535));
	out.errors = {{ErrorCode::transport_malformed, std::uint16_t{0x0001}}, {ErrorCode::transport_operation_unknown, std::uint16_t{0x0002}}};
	read_numbers(r, "operations", parse_operation, out.operations);
	read_numbers(r, "errors", parse_error_code, out.errors);
	if (!r.ok()) return std::unexpected(*r.error());
	return out;
}

} // namespace concordia::ana::wire
