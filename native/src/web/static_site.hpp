// Domain: http-interface
// Web の画面 (web/dist) を配る (計画の決定 48、P8)。TS 版 src/api/register-web.ts の配り方の写し:
//   - 起動時に <root>/index.html を 1 回だけ読む (無ければ配らない。C++ 版は env で root を指したのに無ければ起動しない)
//   - GET・HEAD でファイルがあればそれを返す (ディレクトリならその下の index.html)。種類は拡張子で決める (Hono の表と同じ)
//   - 無ければ /v1 で始まる道と /health 以外は index.html を返す (画面の側の道)。/v1 と /health は呼ぶ側の 404 に任せる
// root の外へは出ない (.. の段・NUL・逆斜線を断り、シンボリックリンクを辿った先も root の下か確かめる)。1 ファイル 32 MiB まで。
// Thread-safety: thread-safe (起動の後は読むだけ)
#pragma once
#include <lapilli/http/server.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::web {

class StaticSiteError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

//拡張子 (先頭の . なし、小文字) から Content-Type。知らない拡張子は nullopt
std::optional<std::string> mime_type_for(std::string_view extension);

class StaticSite {
	//open だけが作れる印
	struct Opened {
		explicit Opened() = default;
	};

public:
	StaticSite(Opened, std::filesystem::path root, std::string index_html) : root_(std::move(root)), index_html_(std::move(index_html)) {}
	//root に index.html が無ければ投げる
	static std::unique_ptr<StaticSite> open(const std::filesystem::path& root);

	//配るものがあれば応答、無ければ nullopt (呼ぶ側の 404 へ)
	[[nodiscard]] std::optional<lapilli::http::ServerResponse> serve(const lapilli::http::ServerRequest& request) const;

private:
	[[nodiscard]] std::optional<lapilli::http::ServerResponse> file(std::string_view path, bool head) const;

	std::filesystem::path root_;
	std::string index_html_;
};

} // namespace concordia::web
