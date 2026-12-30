// Domain: taskflow
// Actio を、HTTP のほかの運び方 (サービス間の通信) で呼ぶ口。本体は chain/actio_link。
#pragma once
#include <lapilli/json.hpp>

#include <chrono>
#include <optional>
#include <string>

namespace concordia::actio {

struct LinkReply {
	int status = 0;	//HTTP の口の status と同じ読み方
	lapilli::Json body;
};

class Link {
public:
	Link() = default;
	virtual ~Link() = default;
	Link(const Link&) = delete;
	Link& operator=(const Link&) = delete;

	//この運び方で頼めない要求なら、何も送らずに nullopt。届かない・答えが無いは lapilli::http::FetchError
	virtual std::optional<LinkReply> call(const std::string& method, const std::string& path, const std::optional<lapilli::Json>& body,
		std::chrono::milliseconds timeout) = 0;
};

} // namespace concordia::actio
