// Domain: review-relay
// @implements SPEC-CC-REVIEW-RELAY-ASK
#include "review_relay/ask.hpp"

#include "nexus/secret_shapes.hpp"

#include <algorithm>
#include <cstddef>

namespace concordia::review_relay {

namespace {

constexpr std::size_t kMostName = 200;
constexpr std::size_t kMostRef = 255;
constexpr std::size_t kMostTitle = 1024;	//Revisor は 256 文字まで。ここではバイト
constexpr std::size_t kMostBody = std::size_t{64} * 1024;
constexpr std::size_t kMostAuthor = 400;
constexpr std::string_view kHex = "0123456789abcdef";
constexpr std::string_view kNameLetters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-";

bool only(std::string_view text, std::string_view letters) { return text.find_first_not_of(letters) == std::string_view::npos; }
bool has_control(std::string_view text) { return std::ranges::any_of(text, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; }); }

bool is_repository(std::string_view text) {
	const auto slash = text.find('/');
	if (text.size() > kMostName || slash == std::string_view::npos || slash == 0 || slash + 1 == text.size()) return false;
	const auto name = text.substr(slash + 1);
	return only(text.substr(0, slash), kNameLetters) && only(name, kNameLetters) && !text.starts_with('.') && name != "." && name != "..";
}

//git の引数や、別の指し方として読まれない枝の名前だけ
bool is_branch(std::string_view text) {
	if (text.empty() || text.size() > kMostRef || has_control(text) || text.starts_with('-') || text.starts_with('/') || text.ends_with('/') || text.ends_with('.') || text.ends_with(".lock")) return false;
	return text.find_first_of(" ~^:?*[\\") == std::string_view::npos && text.find("..") == std::string_view::npos && text.find("//") == std::string_view::npos && text.find("@{") == std::string_view::npos && text != "@";
}

bool is_line(std::string_view text, std::size_t most) { return !text.empty() && text.size() <= most && !has_control(text); }

} // namespace

std::string text_of(const Json& object, const char* name) {
	if (!object.is_object()) return {};
	const auto it = object.find(name);
	return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

bool is_local_pr_id(std::string_view text) { return !text.empty() && text.size() <= 96 && only(text, kNameLetters) && text.front() != '.' && text.front() != '-'; }
bool is_commit(std::string_view text) { return (text.size() == 40 || text.size() == 64) && only(text, kHex); }

std::expected<Json, std::string> read_ask(std::string_view kind, const Json& ask) {
	if (!ask.is_object()) return std::unexpected("ask");
	Json out = Json::object();
	const auto take = [&](const char* name, bool required, const auto& good) {
		const auto it = ask.find(name);
		if (it == ask.end()) return !required;
		if (!it->is_string() || !good(it->template get<std::string>())) return false;
		out[name] = *it;
		return true;
	};
	if (kind == kSubmit) {
		if (!take("repository", true, is_repository)) return std::unexpected("repository");
		if (!take("headRef", true, is_branch)) return std::unexpected("headRef");
		if (!take("title", true, [](const std::string& text) { return is_line(text, kMostTitle); })) return std::unexpected("title");
		if (!take("body", true, [](const std::string& text) { return !text.empty() && text.size() <= kMostBody; })) return std::unexpected("body");
		if (!take("baseRef", false, is_branch)) return std::unexpected("baseRef");
		if (!take("author", false, [](const std::string& text) { return is_line(text, kMostAuthor); })) return std::unexpected("author");
	} else if (kind == kReview) {
		if (!take("localPrId", true, is_local_pr_id)) return std::unexpected("localPrId");
		if (!take("headSha", true, is_commit)) return std::unexpected("headSha");
	} else {
		return std::unexpected("kind");
	}
	//知らない項目は、効かないまま受けずに断る
	if (out.size() != ask.size()) return std::unexpected("unknown field");
	for (const auto& [name, value] : out.items()) {
		if (nexus::find_secret_shape(value.get<std::string>())) return std::unexpected(name + " looks like a secret");
	}
	return out;
}

} // namespace concordia::review_relay
