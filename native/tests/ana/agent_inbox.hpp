// Domain: ana-engine
// 外のエージェントが取りに来る口の、本物の指令の表と専用の口。取りに来る相手だけが偽物。
#pragma once
#include "ana/surface_bench.hpp"
#include "http/instruction_entrance.hpp"
#include "org/store.hpp"

#include <lapilli/http/server.hpp>

#include <cstdio>

namespace concordia::ana::test {

inline const std::string kAgentKey = "synthetic-key-0123456789abcdefghijkl";

class AgentInbox {
public:
	explicit AgentInbox(std::function<std::int64_t()> now)
		: store_(open(), cron::integer_columns()), inbox(store_, std::move(now), [this] {
			  char out[8];
			  std::snprintf(out, sizeof out, "%06x", ++serial_);
			  return std::string(out);
		  }),
		  entrance({"dots.example.test", 0, {"dots"}}, deps()) {}

	lapilli::http::ServerRequest request(const std::string& method, const std::string& target, const Json& body = nullptr) const {
		lapilli::http::ServerRequest out;
		out.method = method;
		const auto mark = target.find('?');
		out.path = target.substr(0, mark);
		if (mark != std::string::npos) out.query = target.substr(mark + 1);
		out.remote_address = "127.0.0.1";	//入り口は同じ機械から渡してくる
		out.headers = {{"host", "dots.example.test"}, {"x-excubitor-token", kAgentKey}};
		if (!body.is_null()) {
			out.headers.emplace_back("content-type", "application/json");
			out.body = lapilli::json::stringify(body);
		}
		return out;
	}
	//偽の dots。公開の口だけを使う
	Json poll() { return lapilli::json::parse(entrance.handle(request("GET", "/v1/instructions?agent=dots")).body).at("data").at("instructions"); }
	int ack(const std::string& id) { return entrance.handle(request("POST", "/v1/instructions/" + id + "/ack", {{"agent", "dots"}})).status; }
	int result(const std::string& id, const Json& detail, const std::string& status = "done", const std::string& summary = "終わった") {
		return entrance.handle(request("POST", "/v1/instructions/" + id + "/result", {{"agent", "dots"}, {"status", status}, {"summary", summary}, {"detail", detail}})).status;
	}
	std::size_t made() { return inbox.history(std::nullopt, std::nullopt, 100).size(); }

private:
	lapilli::sqlite::Database open() {
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		auto db = lapilli::sqlite::Database::open(dir_.file("inbox.db"), options);
		cron::ensure_schema(db);
		return db;
	}
	http::InstructionRouteDeps deps() {
		http::InstructionRouteDeps out;
		out.instructions = &inbox;
		out.token = [] { return std::optional(kAgentKey); };
		return out;
	}
	TempDir dir_;
	int serial_ = 0;
	org::Store store_;

public:
	cron::Instructions inbox;
	http::InstructionEntrance entrance;
};

} // namespace concordia::ana::test
