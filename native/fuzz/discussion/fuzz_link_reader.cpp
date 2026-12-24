// Domain: team-discussion-conversation
// 公開リンクの応答の読み取り (link_reader.cpp・document.cpp) に、でたらめな入力を流す。通信はしない。
// 入力の 1 行目が content-type、残りが本文。PDF と Office は外の道具を起こすので流さない。
#include "discussion/link_reader.hpp"
#include "fuzz_target.hpp"

using namespace concordia::discussion;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
	const auto input = concordia::fuzz::text_of(data, size);
	const auto line = input.find('\n');
	const std::string type(input.substr(0, line));
	const std::string body(line == std::string_view::npos ? std::string_view() : input.substr(line + 1));
	const auto known = document_type(type);
	if (known && *known != DocumentType::html && *known != DocumentType::text) return 0;
	LinkPorts ports;
	ports.resolve = [](const std::string&, std::chrono::milliseconds) { return std::vector<std::string>{"93.184.216.34"}; };
	ports.request = [&](const lapilli::url::Url&, const std::string&, std::chrono::milliseconds, const BodyLimit& limit) {
		LinkResponse response{.status = 200, .headers = {{"content-type", type}}, .body = {}, .oversized = false};
		const auto allowed = limit(response);
		response.oversized = body.size() > allowed;
		response.body = body.substr(0, allowed);
		return response;
	};
	const auto page = read_page("https://example.com/", ports);
	//読めても読めなくても、人に見せる文がある
	concordia::fuzz::require(!page.text.empty());
	return 0;
}
