// Domain: service-chain
// 最初の試しの道具 (tools/link_trial)。Cernere と Memoria は偽物で、つなぐ所は本物。
#include "fake_service.hpp"
#include "trial.hpp"

#include <lapilli/test/check.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>

using namespace concordia;
using namespace concordia::link_trial;
using lapilli::Json;
using namespace std::chrono_literals;
namespace stdfs = std::filesystem;

namespace {

constexpr celeritas::ContractErrors kMemoriaErrors{.version_unsupported = 0x0e01, .unauthenticated = 0x0e02, .busy = 0x0e05, .unavailable = 0x0e06};

struct Folder {
	stdfs::path path = stdfs::temp_directory_path() / ("cc-link-trial-" + shared::random_uuid());
	Folder() { stdfs::create_directories(path); }
	~Folder() {
		std::error_code ignored;
		stdfs::remove_all(path, ignored);
	}
	Folder(const Folder&) = delete;
	Folder& operator=(const Folder&) = delete;
	void write(const char* name, const std::string& text, std::ios::openmode mode = std::ios::binary) const { std::ofstream(path / name, mode) << text; }
};

//試し用の Cernere と Memoria。人の操作は、頼まれた文を見て行う
struct World {
	Folder folder;
	test::FakeCernere cernere;
	std::string key = test::new_key();
	test::FakeService memoria{cernere, "memoria", kMemoriaErrors};
	std::string section;	//置いてある節。空なら無い
	bool writable = false;	//権限の入れ間違い
	std::vector<std::string> said;
	std::vector<std::string> asked;
	Settings settings;
	Ports ports;

	World() {
		cernere.enroll(chain::kSelfService, key);
		memoria.answer = [this](const test::FakeService::Asked& ask) -> test::FakeService::Answered {
			if (ask.operation == 0x0e01) return Json::parse(section);
			if (!writable) return std::unexpected(celeritas::Refusal{.code = 0x0e03, .retryable = false, .message = "", .diagnostics = {}});
			section = Json{{"markdown", ask.params["markdown"]}}.dump();
			return Json::parse(section);
		};
		memoria.open({0x0e01, 0x0e02});
		cernere.open();
		opened();
		settings.link.private_key_pem = key;
		settings.link.client_id = "id";
		settings.link.client_secret = "secret";
		settings.link.cernere_keys = {test::fingerprint(cernere.own_key)};
		settings.link.cernere.local_name = cernere.local_name;
		settings.link.memoria = chain::PeerPlace{.url = {}, .local_name = memoria.local_name};
		settings.memoria_url = "http://127.0.0.1:28180";
		settings.memoria_log = folder.path / "memoria.log";
		settings.pace = {.poll = 20ms, .session = 60s, .revoke = 30s, .change = 60s, .hold = 200ms, .hold_poll = 20ms};
		ports.say = [this](const std::string& line) {
			const std::lock_guard lock(mutex_);
			said.push_back(line);
		};
		ports.http = [this](const lapilli::http::ClientRequest& request) {
			lapilli::http::ClientResponse out;
			if (request.method == "PUT") section = Json{{"markdown", Json::parse(request.body)["markdown"]}}.dump();
			out.status = section.empty() ? 404 : 200;
			out.body = section;
			return out;
		};
		ports.ask = [this](const std::string& what) {
			asked.push_back(what);
			if (what.contains("取り消す")) cernere.allow(chain::kSelfService, "memoria", false);
			if (what.contains("もう一度許す")) cernere.allow(chain::kSelfService, "memoria");
			if (what.contains("止める")) cernere.close();
			if (what.contains("始める")) {
				cernere.open();
				opened();
			}
			return true;
		};
	}
	//PowerShell が書いた記録と同じに、英字の間に 0 が入る
	void opened() const {
		std::string wide;
		for (const char c : std::string("[service-link] service session: open\n")) wide += {c, '\0'};
		folder.write("memoria.log", wide, std::ios::binary | std::ios::app);
	}
	[[nodiscard]] bool said_with(std::string_view text) const {
		return std::ranges::any_of(said, [&](const std::string& line) { return line.contains(text); });
	}

private:
	std::mutex mutex_;
};

} // namespace

LAPILLI_TEST("6 つの確かめが、順に合格する。頼むのは、組の取り消しと許し直し、Cernere の停止と開始だけ") {
	World world;
	const bool ok = run(world.settings, world.ports, {});
	for (const auto& line : world.said) {
		if (!ok) std::fprintf(stderr, "%s\n", line.c_str());
		LAPILLI_CHECK(line.find("secret") == std::string::npos && line.find("PRIVATE KEY") == std::string::npos);
	}
	LAPILLI_CHECK(ok);
	LAPILLI_CHECK_EQ(std::ranges::count_if(world.said, [](const std::string& line) { return line.starts_with("[合格]"); }), std::ptrdiff_t{6});
	LAPILLI_CHECK_EQ(world.asked.size(), std::size_t{4});
}

LAPILLI_TEST("書き込みが通ってしまえば不合格。選んだ番号だけを行う") {
	World world;
	world.writable = true;
	LAPILLI_CHECK(!run(world.settings, world.ports, {3}));
	LAPILLI_CHECK(world.said_with("diary:write が入っている") && !world.said_with("--- 1."));
	//取り消されない組も見つける
	world.settings.pace.revoke = 100ms;
	world.ports.ask = [](const std::string&) { return true; };
	LAPILLI_CHECK(!run(world.settings, world.ports, {4}));
	LAPILLI_CHECK(world.said_with("取り消しても"));
	//答えが来なければ、そこで止める
	world.ports.ask = [](const std::string&) { return false; };
	LAPILLI_CHECK(!run(world.settings, world.ports, {5}));
}

LAPILLI_TEST("設定は決まった項目だけを受け、この PC の試し用の物だけを指す") {
	const Folder folder;
	folder.write("key.pem", test::new_key());
	folder.write("concordia.txt", "client_id=trial-concordia\r\nclient_secret=s-value\r\n");
	folder.write("half.txt", "client_id=trial-concordia\n");
	const Json good{{"cernereUrl", "wss://127.0.0.1:28091"}, {"cernereKeys", {std::string(64, 'a')}}, {"credentialFile", "concordia.txt"}, {"keyFile", "key.pem"},
		{"memoriaUrl", "http://127.0.0.1:28180"}, {"memoriaLog", "m.log"}, {"ports", {28091, 28180}}, {"folders", {"data"}}, {"holdMinutes", 20}};
	const auto read = [&](const Json& value) {
		folder.write("settings.json", value.dump());
		return read_settings(folder.path / "settings.json");
	};
	const auto settings = read(good);
	LAPILLI_CHECK(settings && settings->link.client_id == "trial-concordia" && settings->link.client_secret == "s-value" && settings->memoria_url == "http://127.0.0.1:28180" && settings->memoria_log == folder.path / "m.log");
	for (const auto& [name, value] : {std::pair{"cernereUrl", Json("wss://cernere.example")}, std::pair{"cernereUrl", Json("https://127.0.0.1:1")}, std::pair{"cernereKeys", Json::array({"AA"})},
			 std::pair{"memoriaUrl", Json("http://127.0.0.1:5180")}, std::pair{"memoriaUrl", Json("http://10.0.0.1:28180")}, std::pair{"credentialFile", Json("half.txt")}, std::pair{"keyFile", Json("none.pem")}, std::pair{"holdMinutes", Json(5)},
			 std::pair{"ports", Json::array({80})}, std::pair{"clientSecret", Json("s-value")}}) {
		auto broken = good;
		broken[name] = value;
		const auto refused = read(broken);
		LAPILLI_CHECK(!refused && refused.error().contains(name) && refused.error().find("s-value") == std::string::npos);
	}
	auto missing = good;
	missing.erase("credentialFile");
	LAPILLI_CHECK_EQ(read(missing).error(), std::string("credentialFile が要る"));
	//始める前の点検。鍵も登録もまだ無い
	folder.write("places.json", Json{{"keyFile", "none.pem"}, {"ports", {28091}}, {"folders", {"data"}}}.dump());
	LAPILLI_CHECK_EQ(read_settings(folder.path / "places.json", Reading::places)->ports.size(), std::size_t{1});
	const auto nobody = [](const lapilli::http::ClientRequest&) -> lapilli::http::ClientResponse { throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::connect, "x"); };
	LAPILLI_CHECK(overlaps(*settings, nobody).empty());
	stdfs::create_directories(folder.path / "data" / "inside");
	LAPILLI_CHECK_EQ(overlaps(*settings, nobody).size(), std::size_t{1});
	LAPILLI_CHECK_EQ(overlaps(*settings, [](const lapilli::http::ClientRequest&) { return lapilli::http::ClientResponse{}; }).size(), std::size_t{3});
}
