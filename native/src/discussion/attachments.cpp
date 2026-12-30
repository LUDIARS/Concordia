// Domain: team-discussion-conversation
#include "discussion/attachments.hpp"

#include "discussion/posts.hpp"
#include "org/store.hpp"
#include "shared/unicode.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/fs.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <array>
#include <optional>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace concordia::discussion {

namespace stdfs = std::filesystem;
using lapilli::text::ascii_lower;
using lapilli::text::js_trim;
using std::chrono::milliseconds;
using Clock = std::chrono::steady_clock;

namespace {

constexpr std::size_t kMaxInboxImages = 4;
constexpr std::int64_t kMaxImageFile = 20LL << 20;
constexpr std::size_t kMaxInboxFiles = 10;
constexpr std::int64_t kMaxFile = 25LL << 20;
constexpr milliseconds kImageTimeout{15'000};
constexpr milliseconds kFileTimeout{30'000};
constexpr auto kRetention = std::chrono::hours(7 * 24);
constexpr const char* kInboxName = "concordia-team-discussion-attachments";
constexpr const char* kUnsupportedImage = "対応していない画像形式です（PNG/JPEG/GIF/WebPのみ）";

struct Remote {
	std::string id;
	std::optional<std::string> name;
	std::optional<std::string> content_type;
	std::int64_t size = 0;
	std::string url;
	[[nodiscard]] bool image() const { return is_image_attachment(content_type, name.value_or("")); }
};

//今の投稿の添付。別の投稿が返ったら投げる
std::vector<Remote> fresh_attachments(const AttachmentDeps& deps, const std::string& channel_id, const std::string& message_id) {
	const auto message = deps.guild->message(channel_id, message_id);
	const auto channel = org::text_of(message, "channel_id");
	if (org::text_of(message, "id") != message_id || (channel && *channel != channel_id)) throw std::runtime_error("Discord returned a different message than requested");
	std::vector<Remote> out;
	if (const auto* list = member(message, "attachments"); list && list->is_array()) {
		for (const auto& item : *list) {
			const auto* size = member(item, "size");
			out.push_back({org::text_of(item, "id").value_or(""), org::text_of(item, "filename"), org::text_of(item, "content_type"),
				size && size->is_number_integer() ? size->get<std::int64_t>() : 0, org::text_of(item, "url").value_or("")});
		}
	}
	return out;
}

std::string mime_of(const std::optional<std::string>& value) {
	const auto text = value.value_or("");
	return ascii_lower(js_trim(text.substr(0, text.find(';'))));
}

bool is_supported_image(const std::string& type) { return type == "image/gif" || type == "image/jpeg" || type == "image/png" || type == "image/webp"; }

std::string mib(std::int64_t bytes) { return std::to_string(bytes >> 20) + " MiB"; }

lapilli::http::ClientResponse download(const AttachmentDeps& deps, const std::string& url, std::size_t max, milliseconds timeout, const std::string& too_large, const std::string& unreachable) {
	lapilli::http::ClientRequest request;
	request.url = url;
	request.redirect = lapilli::http::RedirectMode::error;
	request.address_policy = lapilli::http::AddressPolicy::public_only;
	request.timeout = timeout;
	request.connect_timeout = timeout;
	request.max_body = max;
	request.cancel = deps.cancel;
	try {
		return deps.fetch(request);
	} catch (const lapilli::http::FetchError& error) {
		throw InboxError(error.kind() == lapilli::http::FetchErrorKind::too_large ? too_large : unreachable);
	}
}

thinking::Image download_image(const AttachmentDeps& deps, const Remote& image, milliseconds left, std::string* raw = nullptr) {
	const auto declared = mime_of(image.content_type);
	if (declared.starts_with("image/") && !is_supported_image(declared)) throw InboxError(kUnsupportedImage);
	if (image.size <= 0 || image.size > kMaxImageFile) throw InboxError("画像サイズが不正です（上限" + mib(kMaxImageFile) + "）");
	if (!lapilli::url::parse(image.url)) throw InboxError("画像URLが不正です");
	if (!is_discord_cdn(image.url)) throw InboxError("Discord CDN以外の画像URLは受け付けられません");
	const auto response = download(deps, image.url, static_cast<std::size_t>(kMaxImageFile), std::min(left, kImageTimeout), "画像が大きすぎます（上限" + mib(kMaxImageFile) + "）",
		"Discordから画像を取得できませんでした");
	if (!response.ok()) throw InboxError("画像の取得に失敗しました（HTTP " + std::to_string(response.status) + "）");
	const auto received = mime_of(response.header("content-type"));
	if (!received.empty() && !is_supported_image(received) && received != "application/octet-stream") throw InboxError(kUnsupportedImage);
	if (response.body.empty()) throw InboxError("画像が空です");
	const auto actual = image_type_of(response.body);
	if (actual.empty()) throw InboxError(kUnsupportedImage);
	if (raw) *raw = response.body;
	return {actual, {}};
}

std::string safe_id(const std::string& value) {
	std::string out;
	for (const char c : value.substr(0, 80)) out += (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-' ? c : '_';
	return out.empty() ? "unknown" : out;
}

stdfs::path utf8_path(const std::string& text) { return stdfs::path(std::u8string(text.begin(), text.end())); }
std::string utf8_text(const stdfs::path& path) {
	const auto text = path.u8string();
	return {text.begin(), text.end()};
}

//この利用者だけが読める、リンクでないフォルダにする。7 日より古いファイルは消す
void prepare_inbox(const stdfs::path& root, const char* refused) {
	stdfs::create_directories(root);
	const auto status = stdfs::symlink_status(root);
	if (!stdfs::is_directory(status) || stdfs::is_symlink(status)) throw InboxError(refused);
#ifndef _WIN32
	struct stat info {};
	if (lstat(root.c_str(), &info) != 0 || info.st_uid != getuid()) throw InboxError(refused);
	stdfs::permissions(root, stdfs::perms::owner_all);
#endif
	std::error_code ignored;
	const auto oldest = stdfs::file_time_type::clock::now() - kRetention;
	for (stdfs::directory_iterator entry(root, ignored), end; !ignored && entry != end; entry.increment(ignored)) {
		std::error_code failed;
		if (entry->is_regular_file(failed) && entry->last_write_time(failed) < oldest && !failed) stdfs::remove(entry->path(), failed);
	}
}

//書き終えたファイルだけを見せる。同じ投稿を前に保存していれば上書きしない。新しく作ったら true
bool publish(const stdfs::path& root, const std::string& prefix, const stdfs::path& target, const std::string& bytes, const std::string& uuid) {
	const auto temporary = root / (prefix + "." + uuid + ".part");
	const auto drop = [&] {
		std::error_code ignored;
		stdfs::remove(temporary, ignored);
	};
	try {
		lapilli::fs::write_file(temporary, bytes, false);
		stdfs::permissions(temporary, stdfs::perms::owner_read | stdfs::perms::owner_write);
		std::error_code error;
		stdfs::create_hard_link(temporary, target, error);
		if (error && !stdfs::exists(target)) throw stdfs::filesystem_error("the attachment could not be saved", error);
		drop();
		return !error;
	} catch (...) {
		drop();
		throw;
	}
}

//途中で失敗したら、今回作ったファイルを消す
struct Batch {
	std::vector<stdfs::path> created;
	bool kept = false;
	~Batch() {
		if (kept) return;
		for (const auto& path : created) {
			std::error_code ignored;
			stdfs::remove(path, ignored);
		}
	}
};

std::string extension_of(const std::string& type) { return type == "image/jpeg" ? ".jpg" : "." + type.substr(6); }

} // namespace

bool is_discord_cdn(const std::string& value) {
	const auto url = lapilli::url::parse(value);
	return url && url->protocol == "https:" && (url->hostname == "cdn.discordapp.com" || url->hostname == "media.discordapp.net") && url->port.empty() && url->username.empty() &&
		   url->password.empty();
}

std::string image_type_of(std::string_view bytes) {
	if (bytes.starts_with(std::string_view("\x89PNG\r\n\x1a\n", 8))) return "image/png";
	if (bytes.starts_with("\xFF\xD8\xFF")) return "image/jpeg";
	if (bytes.starts_with("GIF87a") || bytes.starts_with("GIF89a")) return "image/gif";
	if (bytes.size() >= 12 && bytes.starts_with("RIFF") && bytes.substr(8, 4) == "WEBP") return "image/webp";
	return {};
}

std::string safe_file_name(const std::string& name) {
	const auto slash = name.find_last_of("\\/");
	std::string cleaned;
	for (const char c : slash == std::string::npos ? name : name.substr(slash + 1)) {
		cleaned += static_cast<unsigned char>(c) < 0x20 || c == 0x7F || std::string_view("<>:\"|?*").find(c) != std::string_view::npos ? '_' : c;
	}
	cleaned.erase(0, std::min(cleaned.find_first_not_of('.'), cleaned.size()));
	cleaned.erase(cleaned.find_last_not_of(". ") + 1);
	cleaned = js_trim(cleaned);
	//拡張子は最後の点から。先頭の点は拡張子にしない
	const auto dot = cleaned.rfind('.');
	const auto full = dot == std::string::npos || dot == 0 ? std::string() : cleaned.substr(dot);
	const auto extension = lapilli::text::js_slice(full, 0, 16);
	const auto safe = lapilli::text::js_slice(cleaned.substr(0, cleaned.size() - full.size()), 0, 80) + extension;
	const auto stem = ascii_lower(safe.substr(0, safe.find('.')));
	const bool device = stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" ||
						(stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem[3] >= '0' && stem[3] <= '9');
	return safe.empty() || device ? "file" + extension : safe;
}

std::map<std::string, ImageRead> read_images(const AttachmentDeps& deps, const Scope& scope, const std::string& message_id, const std::vector<std::string>& ids, milliseconds timeout) {
	const auto deadline = Clock::now() + timeout;
	const auto all = [&](const std::string& reason) {
		std::map<std::string, ImageRead> out;
		for (const auto& id : ids) out.emplace(id, Clock::now() >= deadline ? std::string("画像の取得時間の上限を超えました") : reason);
		return out;
	};
	std::vector<Remote> fresh;
	try {
		fresh = fresh_attachments(deps, scope.channel_id, message_id);
	} catch (const std::exception&) {
		if (deps.warn) deps.warn("team discussion attachment read failed team=" + scope.team_id + " message=" + message_id);
		return all("Discord の画像を取得できませんでした");
	}
	std::erase_if(fresh, [&](const Remote& item) { return !item.image() || std::find(ids.begin(), ids.end(), item.id) == ids.end(); });
	std::map<std::string, ImageRead> out;
	try {
		if (fresh.size() > kMaxInboxImages) throw InboxError("画像は1投稿につき" + std::to_string(kMaxInboxImages) + "枚までです");
		for (const auto& item : fresh) {
			const auto left = std::chrono::duration_cast<milliseconds>(deadline - Clock::now());
			if (left.count() <= 0) return all({});
			std::string bytes;
			auto image = download_image(deps, item, left, &bytes);
			if (bytes.size() > kMaxImageBytes) {
				out.emplace(item.id, std::string("画像入力のサイズ上限を超えました"));
				continue;
			}
			image.base64 = lapilli::crypto::base64_encode(bytes);
			out.emplace(item.id, std::move(image));
		}
	} catch (const InboxError& error) {
		//1 枚でも取れなければ、その投稿の画像は全部「未確認」(TS 版と同じ)
		return all(error.what());
	} catch (const std::exception&) {
		return all("画像の取得または保存中に内部エラーが発生しました");
	}
	return out;
}

AttachmentsResult store_attachments(const AttachmentDeps& deps, const std::string& team_id, const std::string& channel_id, const std::string& message_id) {
	std::vector<Remote> images;
	std::vector<Remote> files;
	try {
		for (auto& item : fresh_attachments(deps, channel_id, message_id)) (item.image() ? images : files).push_back(std::move(item));
	} catch (const std::exception&) {
		if (deps.warn) deps.warn("team discussion attachment read failed team=" + team_id + " message=" + message_id);
		return {"discord_api_error", {}, Json::array()};
	}
	AttachmentsResult out;
	const auto fail = [](const std::string& detail) { return AttachmentsResult{"store_failed", detail, Json::array()}; };
	const auto root = (deps.inbox_root.empty() ? stdfs::temp_directory_path() : deps.inbox_root) / kInboxName / team_id;
	const auto prefix_of = [&](std::size_t index) { return safe_id(team_id) + "-" + safe_id(message_id) + "-" + std::to_string(index + 1); };
	const auto add = [&](const char* kind, const std::string& name, std::int64_t size, const stdfs::path& path, const std::string& url) {
		out.attachments.push_back(Json{{"kind", kind}, {"name", name}, {"size", size}, {"path", utf8_text(path)}, {"url", url}});
	};
	try {
		if (images.size() > kMaxInboxImages) return fail("画像は1投稿につき" + std::to_string(kMaxInboxImages) + "枚までです");
		if (!images.empty()) prepare_inbox(root, "画像保存先を安全に準備できませんでした");
		Batch batch;
		for (std::size_t i = 0; i < images.size(); ++i) {
			std::string bytes;
			const auto image = download_image(deps, images[i], kImageTimeout, &bytes);
			const auto target = root / (prefix_of(i) + extension_of(image.media_type));
			if (publish(root, prefix_of(i), target, bytes, deps.new_uuid())) batch.created.push_back(target);
			add("image", images[i].name.value_or(""), images[i].size, target, images[i].url);
		}
		batch.kept = true;
	} catch (const InboxError& error) {
		return fail(error.what());
	} catch (const std::exception&) {
		return fail("画像の取得または保存中に内部エラーが発生しました");
	}
	try {
		if (files.size() > kMaxInboxFiles) return fail("ファイルは1投稿につき" + std::to_string(kMaxInboxFiles) + "件までです");
		if (!files.empty()) prepare_inbox(root, "ファイルの保存先を安全に準備できませんでした");
		Batch batch;
		for (std::size_t i = 0; i < files.size(); ++i) {
			auto name = js_trim(files[i].name.value_or(""));
			if (name.empty()) name = "file-" + std::to_string(i + 1);
			if (files[i].size < 0 || files[i].size > kMaxFile) return fail("ファイル「" + safe_file_name(name) + "」が大きすぎます（上限" + mib(kMaxFile) + "）");
			if (!is_discord_cdn(files[i].url)) return fail("Discord CDN以外のファイルURLは受け付けられません");
			const auto response = download(deps, files[i].url, static_cast<std::size_t>(kMaxFile), kFileTimeout, "ファイルが大きすぎます（上限" + mib(kMaxFile) + "）",
				"Discordからファイルを取得できませんでした");
			if (!response.ok()) return fail("ファイルの取得に失敗しました（HTTP " + std::to_string(response.status) + "）");
			const auto target = root / utf8_path(prefix_of(i) + "-" + safe_file_name(name));
			if (publish(root, prefix_of(i), target, response.body, deps.new_uuid())) batch.created.push_back(target);
			add("file", name, static_cast<std::int64_t>(response.body.size()), target, files[i].url);
		}
		batch.kept = true;
	} catch (const InboxError& error) {
		return fail(error.what());
	} catch (const std::exception&) {
		return fail("ファイルの取得または保存中に内部エラーが発生しました");
	}
	return out;
}

} // namespace concordia::discussion
