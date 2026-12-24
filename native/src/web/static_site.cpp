// Domain: http-interface
// Web の画面を配る (P8)。説明は static_site.hpp。
#include "web/static_site.hpp"

#include <lapilli/fs.hpp>
#include <lapilli/url.hpp>

#include <array>
#include <utility>

namespace concordia::web {

namespace {

constexpr std::size_t kMaxFileBytes = 32U * 1024 * 1024;

//Hono の utils/mime の基本の表 (text/* には charset を付ける)
constexpr std::array<std::pair<std::string_view, std::string_view>, 51> kMimeTypes = {{
	{"aac", "audio/aac"}, {"avi", "video/x-msvideo"}, {"avif", "image/avif"}, {"av1", "video/av1"}, {"bin", "application/octet-stream"},
	{"bmp", "image/bmp"}, {"css", "text/css"}, {"csv", "text/csv"}, {"eot", "application/vnd.ms-fontobject"}, {"epub", "application/epub+zip"},
	{"gif", "image/gif"}, {"gz", "application/gzip"}, {"htm", "text/html"}, {"html", "text/html"}, {"ico", "image/x-icon"}, {"ics", "text/calendar"},
	{"jpeg", "image/jpeg"}, {"jpg", "image/jpeg"}, {"js", "text/javascript"}, {"json", "application/json"}, {"jsonld", "application/ld+json"},
	{"map", "application/json"}, {"mid", "audio/x-midi"}, {"midi", "audio/x-midi"}, {"mjs", "text/javascript"}, {"mp3", "audio/mpeg"},
	{"mp4", "video/mp4"}, {"mpeg", "video/mpeg"}, {"oga", "audio/ogg"}, {"ogv", "video/ogg"}, {"ogx", "application/ogg"}, {"opus", "audio/opus"},
	{"otf", "font/otf"}, {"pdf", "application/pdf"}, {"png", "image/png"}, {"rtf", "application/rtf"}, {"svg", "image/svg+xml"},
	{"tif", "image/tiff"}, {"tiff", "image/tiff"}, {"ts", "video/mp2t"}, {"ttf", "font/ttf"}, {"txt", "text/plain"}, {"wasm", "application/wasm"},
	{"webm", "video/webm"}, {"weba", "audio/webm"}, {"webmanifest", "application/manifest+json"}, {"webp", "image/webp"}, {"woff", "font/woff"},
	{"woff2", "font/woff2"}, {"xhtml", "application/xhtml+xml"}, {"xml", "application/xml"},
}};

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

//root の下の相対の段に分ける。.. ・空でない . ・NUL・逆斜線は断る
std::optional<std::filesystem::path> relative_of(std::string_view decoded) {
	std::filesystem::path out;
	std::size_t start = 0;
	while (start <= decoded.size()) {
		const auto end = decoded.find('/', start);
		const auto segment = decoded.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
		if (segment == "..") return std::nullopt;
		if (segment.find('\0') != std::string_view::npos || segment.find('\\') != std::string_view::npos) return std::nullopt;
		if (!segment.empty() && segment != ".") out /= std::string(segment);
		if (end == std::string_view::npos) break;
		start = end + 1;
	}
	return out;
}

bool inside(const std::filesystem::path& root, const std::filesystem::path& target) {
	const auto relative = target.lexically_relative(root);
	if (relative.empty()) return false;
	const auto first = *relative.begin();
	return first != ".." && !relative.is_absolute();
}

lapilli::http::ServerResponse html(std::string body) {
	return lapilli::http::ServerResponse::text(200, std::move(body), "text/html; charset=UTF-8");
}

} // namespace

std::optional<std::string> mime_type_for(std::string_view extension) {
	std::string key;
	key.reserve(extension.size());
	for (const char c : extension) key.push_back(lower(c));
	for (const auto& [ext, type] : kMimeTypes) {
		if (ext == key) return type.rfind("text", 0) == 0 ? std::string(type) + "; charset=utf-8" : std::string(type);
	}
	return std::nullopt;
}

std::unique_ptr<StaticSite> StaticSite::open(const std::filesystem::path& root) {
	std::error_code ec;
	const auto canonical = std::filesystem::canonical(root, ec);
	if (ec) throw StaticSiteError("web dist root is not readable: " + ec.message());
	const auto index = lapilli::fs::read_file(canonical / "index.html", kMaxFileBytes);
	if (index.status != lapilli::fs::ReadStatus::ok) throw StaticSiteError("web dist root has no readable index.html: " + index.error);
	return std::unique_ptr<StaticSite>(new StaticSite(canonical, index.bytes));
}

std::optional<lapilli::http::ServerResponse> StaticSite::file(std::string_view path, bool head) const {
	const auto decoded = lapilli::url::decode_uri_component(path);
	if (!decoded) return std::nullopt;
	const auto relative = relative_of(*decoded);
	if (!relative) return std::nullopt;
	std::error_code ec;
	auto target = std::filesystem::canonical(root_ / *relative, ec);
	if (ec) return std::nullopt;
	if (std::filesystem::is_directory(target, ec)) target = std::filesystem::canonical(target / "index.html", ec);
	if (ec || !std::filesystem::is_regular_file(target, ec) || !inside(root_, target)) return std::nullopt;
	const auto read = lapilli::fs::read_file(target, kMaxFileBytes);
	if (read.status != lapilli::fs::ReadStatus::ok) return std::nullopt;
	auto extension = target.extension().string();
	if (!extension.empty()) extension.erase(0, 1);
	const auto type = mime_type_for(extension).value_or("application/octet-stream");
	auto response = lapilli::http::ServerResponse::text(200, head ? std::string() : read.bytes, type);
	if (head) lapilli::http::set_header(response.headers, "content-length", std::to_string(read.bytes.size()));
	return response;
}

std::optional<lapilli::http::ServerResponse> StaticSite::serve(const lapilli::http::ServerRequest& request) const {
	const bool head = request.method == "HEAD";
	if (request.method != "GET" && !head) return std::nullopt;
	if (auto found = file(request.path, head)) return found;
	const std::string_view path = request.path;
	if (path.rfind("/v1", 0) == 0 || path == "/health") return std::nullopt;
	return html(head ? std::string() : index_html_);
}

} // namespace concordia::web
