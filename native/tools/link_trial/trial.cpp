// Domain: service-chain
#include "trial.hpp"

#include "chain/json_bridge.hpp"
#include "chain/service_link.hpp"
#include "chain/single_call.hpp"
#include "shared/text.hpp"

#include <lapilli/json.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>

namespace concordia::link_trial {

using lapilli::Json;
using lapilli::http::ClientRequest;
using std::chrono::milliseconds;
using std::chrono::steady_clock;
namespace stdfs = std::filesystem;

namespace {

constexpr std::uint16_t kForbidden = 0x0e03;
constexpr milliseconds kWait{15'000};
constexpr const char* kSection = "/api/diary/2000-01-01/sections/link-trial";	//ほかの物が書かない日付と名前
constexpr std::string_view kOpen = "service session: open";
constexpr std::string_view kCut = "service session: cut";
constexpr std::uint16_t kRunningMemoria = 5180;	//今の Memoria の port。試しでは使わせない

stdfs::path utf8_path(const std::string& text) { return {std::u8string(text.begin(), text.end())}; }

std::optional<std::string> read_file(const stdfs::path& path) {
	std::ifstream file(path, std::ios::binary);
	if (!file) return std::nullopt;
	std::string out(std::istreambuf_iterator<char>(file), {});
	//PowerShell の書き出しは UTF-16 のことがある。探すのは英字だけなので、0 を抜けば読める
	std::erase(out, '\0');
	return out;
}

//「名前=値」の行の値。無ければ空
std::string line_value(std::string_view text, std::string_view name) {
	for (std::size_t at = 0; at < text.size();) {
		const auto end = std::min(text.find('\n', at), text.size());
		auto line = text.substr(at, end - at);
		at = end + 1;
		while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
		if (line.starts_with(name)) return std::string(line.substr(name.size()));
	}
	return "";
}

std::size_t count_of(std::string_view text, std::string_view word) {
	std::size_t out = 0;
	for (auto at = text.find(word); at != std::string_view::npos; at = text.find(word, at + word.size())) ++out;
	return out;
}

bool is_this_pc(const lapilli::url::Url& url) { return url.hostname == "localhost" || url.hostname == "127.0.0.1" || url.hostname == "[::1]"; }

std::string text_at(const Json& value, const char* name) {
	if (!value.is_object()) return "";
	const auto it = value.find(name);
	return it != value.end() && it->is_string() ? it->get<std::string>() : "";
}

std::string ms_text(steady_clock::duration time) { return std::to_string(std::chrono::duration_cast<milliseconds>(time).count()) + " ms"; }

//通信の記録。知りたいのは、Cernere とのセッションが開いた数と切れた数だけ。Thread-safety: thread-safe
class LinkLog {
public:
	explicit LinkLog(std::function<void(const std::string&)> say) : say_(std::move(say)) {}
	void add(const std::string& line) {
		{
			const std::lock_guard lock(mutex_);
			if (line.starts_with(kOpen)) ++opened_;
			if (line.starts_with(kCut)) ++cut_;
		}
		say_("       (" + line + ")");
	}
	int opened() const {
		const std::lock_guard lock(mutex_);
		return opened_;
	}
	int cut() const {
		const std::lock_guard lock(mutex_);
		return cut_;
	}

private:
	std::function<void(const std::string&)> say_;
	mutable std::mutex mutex_;
	int opened_ = 0;
	int cut_ = 0;
};

struct Outcome {
	bool ok = false;
	std::string detail;
};

class Trial {
public:
	Trial(const Settings& settings, const Ports& ports) : settings_(settings), ports_(ports), log_(std::make_shared<LinkLog>(ports.say)) {
		auto started = chain::ServiceLink::start(settings.link, [log = log_](const std::string& line) { log->add(line); });
		if (!started) throw std::runtime_error(started.error());
		link_ = std::move(*started);
		memoria_.emplace(link_, chain::kMemoriaPeer, *settings.link.memoria);
	}
	~Trial() { link_->stop(); }
	Trial(const Trial&) = delete;
	Trial& operator=(const Trial&) = delete;

	Outcome step(int number) {
		switch (number) {
			case 1: return session();
			case 2: return read_prepared();
			case 3: return write_refused();
			case 4: return pair_revoked();
			case 5: return cernere_restarted();
			default: return held();
		}
	}

private:
	//本体と同じ読み替えを通した、日記の節への要求
	celeritas::Answer call(const char* method, const std::string& body = "") const {
		const auto asked = chain::memoria_call(method, kSection, body);
		if (!asked) throw std::logic_error("link trial: no operation for the section");
		return memoria_->call(asked->operation, asked->params, kWait);
	}
	static std::string reason(const celeritas::Answer& answer) {
		if (answer.body) return "読めた";
		if (answer.refused) return "断られた (error " + std::to_string(answer.refused->code) + ")";
		return "届かない (" + std::string(celeritas::to_string(answer.lost)) + ")";
	}
	lapilli::http::ClientResponse http(const std::string& method, const std::string& body = "") const {
		ClientRequest request;
		request.method = method;
		request.url = settings_.memoria_url + kSection;
		request.timeout = kWait;
		if (!body.empty()) request.headers = {{"content-type", "application/json"}};
		request.body = body;
		return ports_.http(request);
	}
	template <class Ready>
	bool until(milliseconds limit, const Ready& ready) const {
		for (const auto end = steady_clock::now() + limit;;) {
			if (ready()) return true;
			if (steady_clock::now() >= end) return false;
			std::this_thread::sleep_for(settings_.pace.poll);
		}
	}
	bool opens() const {
		return until(settings_.pace.session, [&] { return log_->opened() > log_->cut(); });
	}
	std::size_t memoria_opened() const { return count_of(read_file(settings_.memoria_log).value_or(""), kOpen); }
	bool readable() const { return call("GET").body.has_value(); }
	//節を用意する。もうあれば書き直さない
	void prepare() {
		if (http("GET").status == 200) return;
		const auto put = http("PUT", Json{{"title", "通信の試し"}, {"markdown", "用意した節 " + shared::random_uuid()}}.dump());
		if (!put.ok()) throw std::runtime_error("試し用の Memoria に節を用意できない (HTTP " + std::to_string(put.status) + ")");
	}

	Outcome session() const {
		if (!opens()) return {false, "Concordia の側で、Cernere とのセッションが開かない。鍵の登録、client id、client secret、Cernere の URL と指紋を見る"};
		if (!until(settings_.pace.session, [&] { return memoria_opened() > 0; })) return {false, "Memoria の記録に「" + std::string(kOpen) + "」が無い。Memoria の設定と、memoriaLog の場所を見る"};
		return {true, "Concordia の側と Memoria の側の両方で開いた"};
	}
	Outcome read_prepared() {
		prepare();
		if (!opens()) return {false, "Cernere とのセッションが開かない"};
		//開いた直後は、組と相手の一覧がまだ届いていないことがある
		until(settings_.pace.session, [&] { return readable(); });
		const auto began = steady_clock::now();
		const auto answer = call("GET");
		const auto took = steady_clock::now() - began;
		if (!answer.body) return {false, reason(answer) + "。concordia から memoria への組と、concordia の権限 diary:read を見る"};
		const auto held = http("GET");
		const auto wanted = lapilli::json::try_parse(held.body);
		if (!wanted) return {false, "Memoria の HTTP の口の答えを読めない"};
		const auto got = chain::from_portus(*answer.body);
		if (text_at(got, "markdown").empty() || text_at(got, "markdown") != text_at(*wanted, "markdown")) return {false, "読んだ中身が、用意した節と違う"};
		return {true, "用意した節と同じ中身を読めた (" + ms_text(took) + ")"};
	}
	Outcome write_refused() {
		prepare();
		if (!opens() || !until(settings_.pace.session, [&] { return readable(); })) return {false, "先に 2 (読む) が通ることを確かめる"};
		const auto before = http("GET").body;
		const auto answer = call("PUT", Json{{"title", "書けてはいけない"}, {"markdown", "書けてはいけない"}}.dump());
		const auto after = http("GET").body;
		if (before != after) return {false, "断られるはずの書き込みで、節が変わった。concordia の権限に diary:write が入っている"};
		if (!answer.refused || answer.refused->code != kForbidden) return {false, "MEMORIA_FORBIDDEN (error " + std::to_string(kForbidden) + ") で断られるはずが、" + reason(answer)};
		return {true, "MEMORIA_FORBIDDEN で断られ、節は変わっていない"};
	}
	Outcome pair_revoked() {
		prepare();
		if (!opens() || !until(settings_.pace.session, [&] { return readable(); })) return {false, "先に 2 (読む) が通ることを確かめる"};
		const int cut = log_->cut();
		if (!ports_.ask("Cernere で、concordia から memoria への組を取り消す")) return {false, "取り消したという答えが無い"};
		const auto began = steady_clock::now();
		celeritas::Answer last;
		const bool stopped = until(settings_.pace.revoke, [&] {
			last = call("GET");
			return !last.body;
		});
		const auto took = steady_clock::now() - began;
		const bool session_kept = log_->cut() == cut;
		if (!ports_.ask("Cernere で、同じ組をもう一度許す")) return {false, "許したという答えが無い。組は取り消したまま"};
		const bool back = until(settings_.pace.change, [&] { return readable(); });
		if (!stopped) return {false, "取り消しても、" + ms_text(settings_.pace.revoke) + " の間読めた"};
		if (!session_kept) return {false, "読めなくなったが、Cernere とのセッションも切れていた。取り消しのせいか分からないので、もう一度行う"};
		if (!back) return {false, "許し直しても読めない"};
		return {true, "取り消したと答えてから " + ms_text(took) + " の内に読めなくなり (" + reason(last) + ")、許し直すと読めた"};
	}
	Outcome cernere_restarted() {
		prepare();
		if (!opens() || !until(settings_.pace.session, [&] { return readable(); })) return {false, "先に 2 (読む) が通ることを確かめる"};
		const int cut = log_->cut();
		const auto memoria_before = memoria_opened();
		if (!ports_.ask("試し用の Cernere だけを止める")) return {false, "止めたという答えが無い"};
		if (!until(settings_.pace.change, [&] { return log_->cut() > cut; })) return {false, "止めたことが伝わってこない"};
		const bool kept = readable();
		if (!ports_.ask("試し用の Cernere を、同じ設定でもう一度始める")) return {false, "始めたという答えが無い"};
		const auto began = steady_clock::now();
		if (!until(settings_.pace.change, [&] { return log_->opened() > log_->cut(); })) return {false, "Concordia の側がつなぎ直さない"};
		if (!until(settings_.pace.change, [&] { return memoria_opened() > memoria_before; })) return {false, "Memoria の側がつなぎ直さない"};
		const auto took = steady_clock::now() - began;
		if (!until(settings_.pace.session, [&] { return readable(); })) return {false, "つなぎ直した後に読めない"};
		return {true, "両方が自分でつなぎ直し (" + ms_text(took) + ")、読めた。止まっている間は" + (kept ? "手元の資格で読めた" : "読めなかった")};
	}
	Outcome held() {
		prepare();
		if (!opens() || !until(settings_.pace.session, [&] { return readable(); })) return {false, "先に 2 (読む) が通ることを確かめる"};
		const auto minutes = std::chrono::duration_cast<std::chrono::minutes>(settings_.pace.hold).count();
		ports_.say("       " + std::to_string(minutes) + " 分の間、続けて読む。このまま待つ");
		const auto began = steady_clock::now();
		std::int64_t reads = 0;
		for (auto told = began; steady_clock::now() - began < settings_.pace.hold;) {
			std::this_thread::sleep_for(settings_.pace.hold_poll);
			const auto answer = call("GET");
			const auto now = steady_clock::now();
			const auto passed = std::to_string(std::chrono::duration_cast<std::chrono::minutes>(now - began).count()) + " 分";
			if (!answer.body) return {false, passed + "のところで" + reason(answer)};
			++reads;
			if (now - told < std::chrono::minutes(5)) continue;
			told = now;
			ports_.say("       " + passed + "たった。" + std::to_string(reads) + " 回とも読めている");
		}
		return {true, std::to_string(minutes) + " 分の間、" + std::to_string(reads) + " 回とも読めた (資格の期限の 15 分を越えた)"};
	}

	const Settings& settings_;
	const Ports& ports_;
	std::shared_ptr<LinkLog> log_;	//通信の糸も持つ
	std::shared_ptr<chain::ServiceLink> link_;
	std::optional<chain::SingleCaller> memoria_;
};

const char* name_of(int step) {
	switch (step) {
		case 1: return "両方が Cernere とのセッションを開く";
		case 2: return "用意した日記の節を読む";
		case 3: return "書き込みは断られ、何も書かれない";
		case 4: return "組を取り消すと、数秒で読めなくなる";
		case 5: return "Cernere を止めて戻すと、自分でつなぎ直す";
		default: return "資格の期限を越えても読める";
	}
}

} // namespace

std::expected<Settings, std::string> read_settings(const stdfs::path& file, Reading reading) {
	const auto text = read_file(file);
	if (!text) return std::unexpected("設定のファイルを開けない");
	const auto json = lapilli::json::try_parse(*text);
	if (!json || !json->is_object()) return std::unexpected("設定のファイルが JSON でない");
	const auto place = [&](const std::string& path) { return file.parent_path() / utf8_path(path); };	//相対の場所は、設定のファイルから見る
	Settings out;
	for (const auto& [name, value] : json->items()) {
		if (reading == Reading::places && name != "ports" && name != "folders") continue;
		const auto problem = [&name] { return std::unexpected(name + " の形が違う"); };
		if (name == "cernereUrl") {
			const auto url = value.is_string() ? lapilli::url::parse(value.get<std::string>()) : std::nullopt;
			if (!url || url->protocol != "wss:" || !is_this_pc(*url)) return std::unexpected("cernereUrl は、この PC の wss:// の URL");
			out.link.cernere.url = value.get<std::string>();
		} else if (name == "cernereKeys") {
			if (!value.is_array() || value.empty() || value.size() > 2) return problem();
			for (const auto& key : value) {
				const auto print = key.is_string() ? key.get<std::string>() : "";
				if (print.size() != 64 || print.find_first_not_of("0123456789abcdef") != std::string::npos) return std::unexpected("cernereKeys は SHA-256 の小文字の hex 64 桁");
				out.link.cernere_keys.push_back(print);
			}
		} else if (name == "memoriaUrl") {
			const auto url = value.is_string() ? lapilli::url::parse(value.get<std::string>()) : std::nullopt;
			if (!url || url->protocol != "http:" || !is_this_pc(*url)) return std::unexpected("memoriaUrl は、この PC の http:// の URL");
			if (url->port == std::to_string(kRunningMemoria)) return std::unexpected("memoriaUrl が、今の Memoria の port を指している。試し用の物を書く");
			out.memoria_url = "http://" + url->host();
		} else if (name == "credentialFile" && value.is_string()) {
			const auto lines = read_file(place(value.get<std::string>()));
			if (!lines) return std::unexpected("credentialFile を開けない");
			out.link.client_id = line_value(*lines, "client_id=");
			out.link.client_secret = line_value(*lines, "client_secret=");
			if (out.link.client_id.empty() || out.link.client_secret.empty()) return std::unexpected("credentialFile に client_id= と client_secret= の行が要る");
		} else if (name == "keyFile" && value.is_string()) {
			out.link.private_key_pem = read_file(place(value.get<std::string>())).value_or("");
			if (out.link.private_key_pem.empty()) return std::unexpected("keyFile を開けない");
		} else if (name == "memoriaLog" && value.is_string()) {
			out.memoria_log = place(value.get<std::string>());
		} else if (name == "ports" && value.is_array()) {
			for (const auto& port : value) {
				if (!port.is_number_integer() || port.get<std::int64_t>() < 1024 || port.get<std::int64_t>() > 65535) return problem();
				out.ports.push_back(static_cast<std::uint16_t>(port.get<std::int64_t>()));
			}
		} else if (name == "folders" && value.is_array()) {
			for (const auto& folder : value) {
				if (!folder.is_string()) return problem();
				out.folders.push_back(place(folder.get<std::string>()));
			}
		} else if (name == "holdMinutes") {
			if (!value.is_number_integer() || value.get<std::int64_t>() < 16 || value.get<std::int64_t>() > 120) return std::unexpected("holdMinutes は 16 から 120 (資格の期限の 15 分を越える長さ)");
			out.pace.hold = std::chrono::minutes(value.get<std::int64_t>());
		} else {
			return std::unexpected("知らない項目か、形の違う項目: " + name);
		}
	}
	if (reading == Reading::places) return out;
	for (const auto& [name, missing] : {std::pair{"cernereUrl", out.link.cernere.url.empty()}, std::pair{"cernereKeys", out.link.cernere_keys.empty()}, std::pair{"credentialFile", out.link.client_id.empty()},
			 std::pair{"keyFile", out.link.private_key_pem.empty()}, std::pair{"memoriaUrl", out.memoria_url.empty()},
			 std::pair{"memoriaLog", out.memoria_log.empty()}}) {
		if (missing) return std::unexpected(std::string(name) + " が要る");
	}
	out.link.memoria.emplace();
	return out;
}

std::vector<std::string> overlaps(const Settings& settings, const chain::HttpFetch& http) {
	std::vector<std::string> out;
	for (const auto port : settings.ports) {
		ClientRequest request;
		request.url = "http://127.0.0.1:" + std::to_string(port) + "/";
		request.connect_timeout = request.timeout = milliseconds(5'000);
		try {
			http(request);
		} catch (const lapilli::http::FetchError& error) {
			if (error.kind() == lapilli::http::FetchErrorKind::connect) continue;	//誰も待っていない
		}
		out.push_back("port " + std::to_string(port) + " は、もう使われている");
	}
	for (const auto& folder : settings.folders) {
		std::error_code error;
		if (!stdfs::exists(folder, error) || (stdfs::is_directory(folder, error) && stdfs::is_empty(folder, error))) continue;
		const auto name = folder.filename().u8string();
		out.push_back("フォルダ " + std::string(name.begin(), name.end()) + " は、もうあって空でない");
	}
	return out;
}

bool run(const Settings& settings, const Ports& ports, const std::vector<int>& steps) {
	Trial trial(settings, ports);
	std::vector<int> failed;
	for (const int step : steps.empty() ? std::vector<int>{1, 2, 3, 4, 5, 6} : steps) {
		const auto title = std::to_string(step) + ". " + name_of(step);
		ports.say("--- " + title);
		Outcome outcome;
		try {
			outcome = trial.step(step);
		} catch (const std::exception& error) {
			outcome.detail = error.what();
		}
		if (!outcome.ok) failed.push_back(step);
		ports.say((outcome.ok ? "[合格]   " : "[不合格] ") + title + ": " + outcome.detail);
	}
	std::string summary = "全部合格";
	if (!failed.empty()) {
		summary = "不合格:";
		for (const int step : failed) summary += " " + std::to_string(step);
	}
	ports.say("=== " + summary);
	return failed.empty();
}

} // namespace concordia::link_trial
