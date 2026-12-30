// Domain: ana-engine
// @spec ANA-Cc (運営エンジン) の実装の決めごと / 4. 契約の版
#include "ana/contract/cbor.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <vector>

namespace concordia::ana::cbor {

namespace {

void put_head(std::string& out, unsigned major, std::uint64_t value) {
	const auto top = static_cast<unsigned char>(major << 5);
	const auto push = [&out](std::uint64_t v, int bytes) {
		for (int i = bytes - 1; i >= 0; --i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xFFu));
	};
	if (value < 24) {
		out.push_back(static_cast<char>(top | value));
	} else if (value <= 0xFF) {
		out.push_back(static_cast<char>(top | 24));
		push(value, 1);
	} else if (value <= 0xFFFF) {
		out.push_back(static_cast<char>(top | 25));
		push(value, 2);
	} else if (value <= 0xFFFFFFFFu) {
		out.push_back(static_cast<char>(top | 26));
		push(value, 4);
	} else {
		out.push_back(static_cast<char>(top | 27));
		push(value, 8);
	}
}

std::optional<ContractError> put(std::string& out, const Json& value, const std::string& path, std::size_t depth) {
	if (depth > Limits{}.max_depth) return ContractError{path, "深すぎる"};
	switch (value.type()) {
	case Json::value_t::boolean:
		out.push_back(static_cast<char>(value.get<bool>() ? 0xF5 : 0xF4));
		return std::nullopt;
	case Json::value_t::number_unsigned: {
		const auto number = value.get<std::uint64_t>();
		if (number > static_cast<std::uint64_t>(kMaxSafeInteger)) return ContractError{path, "整数が 2^53-1 を超える"};
		put_head(out, 0, number);
		return std::nullopt;
	}
	case Json::value_t::number_integer: {
		const auto number = value.get<std::int64_t>();
		if (number > kMaxSafeInteger || number < -kMaxSafeInteger) return ContractError{path, "整数が 2^53-1 を超える"};
		if (number >= 0) put_head(out, 0, static_cast<std::uint64_t>(number));
		else put_head(out, 1, static_cast<std::uint64_t>(-(number + 1)));
		return std::nullopt;
	}
	case Json::value_t::string: {
		const auto& text = value.get_ref<const std::string&>();
		if (!is_utf8(text)) return ContractError{path, "UTF-8 でない"};
		put_head(out, 3, text.size());
		out += text;
		return std::nullopt;
	}
	case Json::value_t::array: {
		put_head(out, 4, value.size());
		std::size_t index = 0;
		for (const auto& item : value) {
			if (auto error = put(out, item, index_path(path, index++), depth + 1)) return error;
		}
		return std::nullopt;
	}
	case Json::value_t::object: {
		std::vector<std::pair<std::string, const Json*>> members;
		members.reserve(value.size());
		for (const auto& item : value.items()) {
			if (!is_utf8(item.key())) return ContractError{path, "キーが UTF-8 でない"};
			std::string key;
			put_head(key, 3, item.key().size());
			key += item.key();
			members.emplace_back(std::move(key), &item.value());
		}
		//char の比較は符号付きになりうるので、バイトとして比べる
		std::ranges::sort(members, [](const auto& a, const auto& b) {
			return std::ranges::lexicographical_compare(a.first, b.first, [](char x, char y) { return static_cast<unsigned char>(x) < static_cast<unsigned char>(y); });
		});
		for (std::size_t i = 1; i < members.size(); ++i) {
			if (members[i].first == members[i - 1].first) return ContractError{path, "キーが重複している"};
		}
		put_head(out, 5, members.size());
		for (const auto& [key, item] : members) {
			out += key;
			if (auto error = put(out, *item, path + "." + key, depth + 1)) return error;
		}
		return std::nullopt;
	}
	default:
		return ContractError{path, "この契約で許さない型 (null・浮動小数・binary)"};
	}
}

//bytes は decode の呼び出しの間だけ借りる
class ReaderView {
public:
	ReaderView(std::string_view bytes, const Limits& limits, bool canonical) : bytes_(bytes), limits_(limits), canonical_(canonical) {}

	Checked<Json> read_all() {
		auto value = read(0);
		if (!value) return value;
		if (at_ != bytes_.size()) return failure("末尾に余りがある");
		return value;
	}

private:
	[[nodiscard]] std::unexpected<ContractError> failure(std::string message) const {
		return std::unexpected(ContractError{"byte " + std::to_string(at_), std::move(message)});
	}

	//長さ・整数の頭。最短でない表現と不定長は拒む
	Checked<std::pair<unsigned, std::uint64_t>> head() {
		if (at_ >= bytes_.size()) return failure("途中で終わっている");
		const auto first = static_cast<unsigned char>(bytes_[at_++]);
		const unsigned major = first >> 5;
		const unsigned info = first & 0x1Fu;
		if (major == 7) return std::pair{major, static_cast<std::uint64_t>(info)};
		if (info < 24) return std::pair{major, static_cast<std::uint64_t>(info)};
		if (info > 27) return failure("不定長か予約された長さ");
		const std::size_t size = std::size_t{1} << (info - 24);
		if (bytes_.size() - at_ < size) return failure("途中で終わっている");
		std::uint64_t value = 0;
		for (std::size_t i = 0; i < size; ++i) value = (value << 8) | static_cast<unsigned char>(bytes_[at_++]);
		const std::uint64_t least = info == 24 ? 24u : info == 25 ? 0x100u : info == 26 ? 0x10000u : 0x100000000u;
		if (value < least) return failure("最短でない整数か長さ");
		return std::pair{major, value};
	}

	Checked<std::string> text(std::uint64_t size) {
		if (size > bytes_.size() - at_) return failure("途中で終わっている");
		std::string out(bytes_.substr(at_, static_cast<std::size_t>(size)));
		at_ += static_cast<std::size_t>(size);
		if (!is_utf8(out)) return failure("UTF-8 でない");
		return out;
	}

	Checked<Json> read(std::size_t depth) {
		if (depth > limits_.max_depth) return failure("深すぎる");
		if (++items_ > limits_.max_items) return failure("値が多すぎる");
		const auto parsed = head();
		if (!parsed) return std::unexpected(parsed.error());
		const auto [major, value] = *parsed;
		switch (major) {
		case 0:
			if (value > static_cast<std::uint64_t>(kMaxSafeInteger)) return failure("整数が 2^53-1 を超える");
			return Json(static_cast<std::int64_t>(value));
		case 1:
			if (value >= static_cast<std::uint64_t>(kMaxSafeInteger)) return failure("整数が 2^53-1 を超える");
			return Json(-static_cast<std::int64_t>(value) - 1);
		case 3: {
			auto out = text(value);
			if (!out) return std::unexpected(out.error());
			return Json(std::move(*out));
		}
		case 4: {
			if (value > limits_.max_items) return failure("値が多すぎる");
			Json out = Json::array();
			for (std::uint64_t i = 0; i < value; ++i) {
				auto item = read(depth + 1);
				if (!item) return item;
				out.push_back(std::move(*item));
			}
			return out;
		}
		case 5: {
			if (value > limits_.max_items) return failure("値が多すぎる");
			Json out = Json::object();
			std::string_view previous;
			for (std::uint64_t i = 0; i < value; ++i) {
				if (++items_ > limits_.max_items) return failure("値が多すぎる");
				const std::size_t key_at = at_;
				const auto key_head = head();
				if (!key_head) return std::unexpected(key_head.error());
				if (key_head->first != 3) return failure("map のキーは文字列だけ");
				auto key = text(key_head->second);
				if (!key) return std::unexpected(key.error());
				const std::string_view raw = bytes_.substr(key_at, at_ - key_at);
				if (canonical_ && i > 0 && !less(previous, raw)) return failure("キーの並びが決定的でない");
				previous = raw;
				//map に入れる前に重複を見る
				if (out.contains(*key)) return failure("キーが重複している");
				auto item = read(depth + 1);
				if (!item) return item;
				out[*key] = std::move(*item);
			}
			return out;
		}
		case 7:
			if (value == 20) return Json(false);
			if (value == 21) return Json(true);
			return failure("許さない単純値 (null・undefined・浮動小数)");
		default:
			return failure("許さない型 (byte string・tag)");
		}
	}

	static bool less(std::string_view a, std::string_view b) {
		return std::ranges::lexicographical_compare(a, b, [](char x, char y) { return static_cast<unsigned char>(x) < static_cast<unsigned char>(y); });
	}

	std::string_view bytes_;
	Limits limits_;
	bool canonical_;
	std::size_t at_ = 0;
	std::size_t items_ = 0;
};

} // namespace

Checked<std::string> encode(const Json& value) {
	std::string out;
	if (auto error = put(out, value, "$", 0)) return std::unexpected(std::move(*error));
	return out;
}

Checked<Json> decode(std::string_view bytes, const Limits& limits, bool require_canonical) {
	if (bytes.size() > limits.max_bytes) return std::unexpected(ContractError{"", "大きすぎる"});
	return ReaderView(bytes, limits, require_canonical).read_all();
}

Checked<std::string> digest(const Json& value) {
	auto bytes = encode(value);
	if (!bytes) return std::unexpected(bytes.error());
	return lapilli::crypto::sha256_hex(*bytes);
}

} // namespace concordia::ana::cbor
