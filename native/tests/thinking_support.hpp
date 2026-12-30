// Domain: delegated-thinking
// 考える仕事を委託する機能の試験で使う、本物の台帳と、環境の Nexus の代わり。AI は呼ばない。
#pragma once
#include "settings_support.hpp"
#include "thinking/ledger.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/test/check.hpp>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace concordia::test {

//答えを決めておく口。台帳は通さない。held の間は、頼まれたまま答えない
struct StubDesk : thinking::Desk {
	std::function<thinking::Reply(const thinking::Work&)> think;
	std::atomic<bool> held{false};
	std::vector<thinking::Work> asked;	//頼まれた順。同じ名前の見に来ただけの分は数えない
	std::atomic<std::size_t> count{0};	//asked の数。ほかの糸から見る

	static thinking::Reply answered(const std::string& text, bool json = false) {
		thinking::Reply out;
		out.outcome = thinking::Outcome::Answered;
		out.text = text;
		if (json) out.json = lapilli::json::parse(text);
		out.model = "claude-sonnet-5-5";
		return out;
	}
	static thinking::Reply failed(const std::string& reason) {
		thinking::Reply out;
		out.reason = reason;
		return out;
	}
	[[nodiscard]] std::optional<std::string> unavailable() const override { return std::nullopt; }
	std::optional<thinking::Reply> ask(const thinking::Work& work) override {
		const std::lock_guard lock(mutex_);
		const std::pair key{work.feature, work.key};
		//頼んだその場では答えない (本物の口と同じ)
		if (open_.insert(key).second) return asked.push_back(work), count = asked.size(), std::nullopt;
		if (held) return std::nullopt;
		open_.erase(key);
		return think(work);
	}

private:
	std::mutex mutex_;
	std::set<std::pair<std::string, std::string>> open_;
};

struct FakeNexus {
	TempDb files;
	std::int64_t now = 1'798'600'000'000;
	bool open = true;
	std::unique_ptr<thinking::Ledger> ledger;

	FakeNexus() { restart(); }
	//管制の上げ直し
	void restart() {
		thinking::Ledger::Options options;
		options.clock = {[this] { return now; }, [this] { return number(++ids_); }};
		options.open = [this] { return open; };
		ledger.reset();
		ledger = std::make_unique<thinking::Ledger>(files.open(), std::move(options));
	}
	//次の考える仕事を受ける。返るのは渡された入力 (prompt・schema など) に feature を足した物。無ければ nullopt
	std::optional<Json> take() { return next(Json{{"web", true}, {"images", true}}); }
	//環境で読む仕事を受ける
	std::optional<Json> take_read(const std::string& kind) { return next(Json{{"reads", Json::array({kind})}}); }
	//受けた仕事に答える。受けられた番号
	int answer(const Json& result) {
		Json body{{"outcome", "answered"}, {"model", "claude-sonnet-5-5"}, {"text", ""}, {"usage", Json{{"input_tokens", 10}, {"output_tokens", 2}}}};
		body.update(result);
		return ledger->answer("worker_a", Json{{"op", "finish"}, {"claim", claim_}, {"id", work_.at("id")}, {"inputSha256", work_.at("inputSha256")}, {"result", std::move(body)}}).status;
	}
	int answer_text(const std::string& text) { return answer(Json{{"text", text}}); }

private:
	std::optional<Json> next(Json params) {
		claim_ = "claim-" + std::string(32, 'a') + std::to_string(++claims_);
		params["op"] = "next";
		params["claim"] = claim_;
		const auto offered = ledger->answer("worker_a", params).body.at("work");
		if (offered.is_null()) return std::nullopt;
		work_ = offered;
		std::string input;
		for (int part = 0; part < offered.at("parts").get<int>(); ++part) {
			input += lapilli::crypto::base64_decode(ledger->answer("worker_a", Json{{"op", "part"}, {"claim", claim_}, {"id", offered.at("id")}, {"part", part}}).body.at("base64").get<std::string>()).value();
		}
		auto out = lapilli::json::parse(input);
		out["feature"] = offered.at("feature");
		return out;
	}
	static std::string number(int n) { return "00000000-0000-4000-8000-" + std::string(12 - std::to_string(n).size(), '0') + std::to_string(n); }
	int ids_ = 0;
	int claims_ = 0;
	std::string claim_;
	Json work_;
};

} // namespace concordia::test
