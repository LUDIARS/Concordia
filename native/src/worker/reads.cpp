// Domain: execution-worker
// @implements SPEC-CC-DELEGATED-THINKING-READS
#include "worker/reads.hpp"

#include "daily_goals/git_log.hpp"
#include "discussion/notion.hpp"
#include "discussion/notion_reads.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/fs.hpp>
#include <lapilli/http/client.hpp>

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <utility>

namespace concordia::worker {

namespace {

using lapilli::Json;

constexpr std::size_t kMaxInput = 1u << 20;	//読む仕事の頼みは小さい
constexpr std::size_t kMaxText = 800u * 1024;	//管制が受ける答えは 900 KiB まで
constexpr std::chrono::milliseconds kAgain{1000};	//返事を失った時に、初めに聞き直すまで
constexpr std::chrono::minutes kGiveUp{8};	//これより長く届かなければ、管制の側が終わらせている

std::int64_t steady_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::string text_of(const Json& value, const char* key) {
	const auto found = value.find(key);
	return found != value.end() && found->is_string() ? found->get<std::string>() : std::string();
}

//決めた場所そのものか、その下の作業コピー。リンクは先をたどってから比べる
std::string allowed_repo(const std::vector<std::string>& roots, const std::string& repo) {
	namespace fs = std::filesystem;
	std::error_code failed;
	const auto path = lapilli::fs::from_utf8(repo);
	if (!path.is_absolute()) throw ReadFailed("not_allowed");
	const auto real = fs::canonical(path, failed);
	if (failed) throw ReadFailed("not_found");
	const bool inside = std::ranges::any_of(roots, [&](const std::string& root) {
		std::error_code gone;
		const auto top = fs::canonical(lapilli::fs::from_utf8(root), gone);
		return !gone && std::mismatch(top.begin(), top.end(), real.begin(), real.end()).first == top.end();
	});
	if (!inside) throw ReadFailed("not_allowed");
	//ここに .git が無ければ、git が上のフォルダを見に行く
	if (!fs::exists(real / ".git", failed)) throw ReadFailed("not_a_repository");
	return lapilli::fs::to_utf8(real);
}

//Notion を 1 回読む。連携トークンはヘッダーにだけ載る
template <class Read>
Json from_notion(const std::string& token, const std::string& api, const std::atomic<bool>& stop, Read&& read) {
	discussion::NotionDeps deps;
	deps.token = token;
	deps.fetch = [](const lapilli::http::ClientRequest& request) { return lapilli::http::fetch(request); };
	deps.now_ms = steady_ms;
	deps.sleep = [&stop](std::chrono::milliseconds time) {
		for (const auto until = std::chrono::steady_clock::now() + time; !stop && std::chrono::steady_clock::now() < until;) std::this_thread::sleep_for(std::min(time, std::chrono::milliseconds(50)));
	};
	deps.cancel = &stop;
	if (!api.empty()) deps.api = api;
	discussion::NotionReader reader(std::move(deps));
	try {
		auto pages = read(reader);
		auto out = discussion::pages_json(pages);
		//多すぎれば、関係の薄い後ろの資料から落とす
		while (pages.size() > 1 && lapilli::json::stringify(out).size() > kMaxText) {
			pages.pop_back();
			out = discussion::pages_json(pages);
		}
		return out;
	} catch (const discussion::NotionError& error) {
		if (error.status == 401) throw ReadFailed("notion_token", true);
		if (error.status == 400 || error.status == 403 || error.status == 404) throw ReadFailed("not_shared");
		throw ReadFailed("notion_failed");
	}
}

//32 桁の ID だけを受ける。管制の設定が壊れていても、ほかの道を呼ばない
std::string page_id_of(const Json& params, const char* key) {
	const auto id = discussion::notion_page_id(text_of(params, key));
	if (!id) throw ReadFailed("invalid_params");
	return *id;
}

} // namespace

Reader git_log_reader(std::vector<std::string> roots) {
	return [roots = std::move(roots)](const Json& params, const std::atomic<bool>&) {
		const auto since = params.find("since");
		if (since == params.end() || !since->is_number_integer() || *since < 0) throw ReadFailed("invalid_params");
		const auto repo = allowed_repo(roots, text_of(params, "repo"));
		try {
			return Json{{"log", daily_goals::run_git(repo, daily_goals::commit_log_args(since->get<std::int64_t>()))}};
		} catch (const std::exception&) {
			throw ReadFailed("git_failed");
		}
	};
}

Reader notion_material_reader(std::string token, std::string api) {
	return [token = std::move(token), api = std::move(api)](const Json& params, const std::atomic<bool>& stop) {
		discussion::Sources sources;
		sources.summary_page_id = page_id_of(params, "summaryPageId");
		const auto roots = params.find("rootPageIds");
		if (roots == params.end() || !roots->is_array()) throw ReadFailed("invalid_params");
		for (const auto& root : *roots) sources.root_page_ids.push_back(page_id_of(Json{{"id", root}}, "id"));
		const auto question = text_of(params, "question");
		return from_notion(token, api, stop, [&](discussion::NotionReader& reader) { return reader.read(sources, question, [&stop] { return !stop; }); });
	};
}

Reader notion_page_reader(std::string token, std::string api) {
	return [token = std::move(token), api = std::move(api)](const Json& params, const std::atomic<bool>& stop) {
		const auto id = page_id_of(params, "pageId");
		return from_notion(token, api, stop, [&](discussion::NotionReader& reader) { return std::vector{reader.read_article(id)}; });
	};
}

std::map<std::string, Reader> readers_of(const ReadPlaces& places) {
	std::map<std::string, Reader> out;
	if (!places.git_roots.empty()) out.emplace("git-log", git_log_reader(places.git_roots));
	if (!places.discussion_token.empty()) out.emplace(discussion::kReadMaterial, notion_material_reader(places.discussion_token, places.notion_api));
	if (!places.knowledge_token.empty()) out.emplace(discussion::kReadPage, notion_page_reader(places.knowledge_token, places.notion_api));
	return out;
}

Reads::Reads(Options options) : options_(std::move(options)), thread_([this](const std::stop_token& stop) { work(stop); }) {}

Reads::~Reads() {
	stopping_ = true;
	thread_.request_stop();
}

bool Reads::rest(const std::stop_token& stop, std::chrono::milliseconds time) {
	std::unique_lock lock(mutex_);
	wake_.wait_for(lock, stop, time, [] { return false; });
	return !stop.stop_requested();
}

void Reads::work(const std::stop_token& stop) {
	auto pause = options_.idle;
	while (!stop.stop_requested()) {
		const auto done = step(stop);
		if (done && *done) {
			pause = options_.idle;
			continue;
		}
		if (!rest(stop, pause)) return;
		pause = done ? options_.idle : std::min(pause * 2, options_.longest);
	}
}

std::optional<ControlAnswer> Reads::ask(const Json& params, const std::stop_token& stop) {
	const auto body = lapilli::json::stringify(params);
	auto pause = kAgain;
	for (const auto until = std::chrono::steady_clock::now() + kGiveUp; std::chrono::steady_clock::now() < until; pause = std::min(pause * 2, options_.longest)) {
		auto answer = options_.control->put(chain::RelayCall::Think, body);
		if (answer.status < 500) return answer;
		if (!rest(stop, pause)) return std::nullopt;
	}
	return std::nullopt;
}

std::optional<bool> Reads::step(const std::stop_token& stop) {
	if (claim_.empty()) claim_ = lapilli::crypto::sha256_hex(lapilli::crypto::random_bytes(32));
	Json kinds = Json::array();
	for (const auto& [kind, reader] : options_.readers) kinds.push_back(kind);
	const auto answer = options_.control->put(chain::RelayCall::Think, lapilli::json::stringify(Json{{"op", "next"}, {"claim", claim_}, {"reads", std::move(kinds)}}));
	const auto body = lapilli::json::try_parse(answer.body).value_or(Json::object());
	if (answer.status != 200) {
		//届いて断られた鍵は、もう使わない
		if (answer.status < 500) claim_.clear();
		if (const auto why = body.is_object() ? text_of(body, "error") : std::string(); std::exchange(refused_, why) != why) options_.log("管制は読む仕事を渡さない (" + why + ")");
		return std::nullopt;
	}
	refused_.clear();
	const auto offered = body.is_object() ? body.value("work", Json()) : Json();
	if (!offered.is_object()) return false;	//同じ鍵で聞き続けてよい
	const auto claim = std::exchange(claim_, {});
	const auto kind = text_of(offered, "read");
	Json params{{"op", "finish"}, {"claim", claim}, {"id", offered.value("id", Json())}, {"inputSha256", offered.value("inputSha256", Json())}};
	if (const auto input = input_of(offered, claim, stop)) {
		params["result"] = read(kind, *input);
		if (!stop.stop_requested()) finish(offered, std::move(params), stop);
	}
	return true;
}

std::optional<std::string> Reads::input_of(const Json& offered, const std::string& claim, const std::stop_token& stop) {
	const auto parts = offered.value("parts", std::int64_t{0});
	std::string input;
	for (std::int64_t part = 0; part < parts && input.size() <= kMaxInput; ++part) {
		const auto answer = ask(Json{{"op", "part"}, {"claim", claim}, {"id", offered.at("id")}, {"part", part}}, stop);
		const auto body = answer && answer->status == 200 ? lapilli::json::try_parse(answer->body) : std::nullopt;
		auto bytes = body && body->is_object() ? lapilli::crypto::base64_decode(text_of(*body, "base64")) : std::nullopt;
		if (!bytes) return std::nullopt;
		input += *bytes;
	}
	if (input.empty() || lapilli::crypto::sha256_hex(input) != text_of(offered, "inputSha256")) return std::nullopt;
	return input;
}

Json Reads::read(const std::string& kind, const std::string& input) {
	const auto failed = [&](const std::string& reason, bool unavailable) {
		options_.log(kind + " を読めない (" + reason + ")");
		return Json{{"outcome", unavailable ? "unavailable" : "failed"}, {"model", ""}, {"text", ""}, {"usage", nullptr}, {"reason", reason}};
	};
	try {
		const auto found = options_.readers.find(kind);
		const auto asked = lapilli::json::try_parse(input);
		if (found == options_.readers.end() || !asked || !asked->is_object() || text_of(*asked, "read") != kind) return failed("invalid_work", false);
		auto text = lapilli::json::stringify(found->second(asked->value("params", Json::object()), stopping_));
		if (text.size() > kMaxText) return failed("too_large", false);
		return Json{{"outcome", "answered"}, {"model", ""}, {"text", std::move(text)}, {"usage", nullptr}, {"reason", ""}};
	} catch (const ReadFailed& error) {
		return failed(error.what(), error.unavailable());
	} catch (const std::exception&) {
		//例外の文は場所などを含みうるので残さない
		return failed("read_failed", false);
	}
}

void Reads::finish(const Json& offered, Json params, const std::stop_token& stop) {
	const auto kind = text_of(offered, "read");
	const auto answer = ask(params, stop);
	if (!answer || answer->status != 200) options_.log(kind + " の答えを受けてもらえなかった");
	else if (text_of(params.at("result"), "outcome") == "answered") options_.log(kind + " を読んで返した");
}

} // namespace concordia::worker
