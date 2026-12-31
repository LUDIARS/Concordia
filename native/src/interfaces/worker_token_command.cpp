// Domain: http-interface
// @spec ワーカーが公開の 443 から管制へつなぐ道 / 3. トークン
#include "interfaces/worker_token_command.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <map>
#include <optional>
#include <thread>

namespace concordia::interfaces {

namespace {

constexpr int kRefused = 1;
constexpr int kUsage = 2;
constexpr int kNotConfirmed = 3;
constexpr std::int64_t kEveryMs = 3000;
constexpr int kMostPolls = 210;	//管制が控えを捨てる 10 分より少し長く
constexpr const char* kUsageText = "concordia-cli worker-token issue --worker <名前> --sites <拠点,…> [--days <日数>] [--thinking yes] [--reviews yes] [--loop-site <拠点>]\n"
								   "concordia-cli worker-token rotate --worker <名前> [--days <日数>]\n"
								   "concordia-cli worker-token revoke --worker <名前>\n";

std::optional<Json> read_ask(const std::vector<std::string>& args) {
	if (args.empty() || (args[0] != "issue" && args[0] != "rotate" && args[0] != "revoke") || args.size() % 2 == 0) return std::nullopt;
	std::map<std::string, std::string> given;
	for (std::size_t i = 1; i < args.size(); i += 2) {
		if (!given.emplace(args[i], args[i + 1]).second) return std::nullopt;
	}
	const auto take = [&](const char* name) {
		auto node = given.extract(name);
		return node ? std::optional(node.mapped()) : std::nullopt;
	};
	const auto worker = take("--worker");
	if (!worker) return std::nullopt;
	Json out{{"action", args[0]}, {"worker", *worker}};
	if (args[0] == "issue") {
		const auto sites = take("--sites");
		if (!sites) return std::nullopt;
		out["sites"] = Json::array();
		for (std::size_t start = 0; start <= sites->size();) {
			const auto end = std::min(sites->find(',', start), sites->size());
			if (end > start) out["sites"].push_back(sites->substr(start, end - start));
			start = end + 1;
		}
	}
	if (args[0] == "issue") {
		for (const auto& [option, name] : {std::pair{"--thinking", "thinking"}, std::pair{"--reviews", "reviews"}}) {
			const auto chosen = take(option);
			if (chosen && *chosen != "yes") return std::nullopt;
			if (chosen) out[name] = true;
		}
		if (auto site = take("--loop-site")) out["loopSite"] = std::move(*site);
	}
	if (args[0] != "revoke") {
		const auto text = take("--days").value_or("90");
		int days = 0;
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), days);
		if (error != std::errc() || end != text.data() + text.size()) return std::nullopt;
		out["days"] = days;
	}
	return given.empty() ? std::optional(out) : std::nullopt;
}

} // namespace

int run_worker_token(const std::vector<std::string>& args, const CliDeps& deps) {
	const auto ask = read_ask(args);
	if (!ask) {
		*deps.err << kUsageText;
		return kUsage;
	}
	auto admin = deps.admin_token.value_or("");
	if (admin.empty() && deps.terminal.interactive) admin = config::trim(deps.terminal.ask_secret("管理トークン: "));
	if (admin.empty()) {
		*deps.err << "管理トークンがありません。\n";
		return kNotConfirmed;
	}
	const auto post = [&](const char* path, const Json& body) { return send(deps.config, deps.fetch, Call{.method = "POST", .path = path, .body = body}, admin); };
	const auto opened = post("/v1/admin/worker-tokens/requests", *ask);
	if (!opened.ok) {
		*deps.err << (opened.status == 0 ? std::string("Cc に届きません") : "Cc が断りました (" + std::to_string(opened.status) + ")") << "\n" << lapilli::json::stringify(opened.body) << "\n";
		return kRefused;
	}
	*deps.err << "Cc の画面の「ワーカー」で、次の合言葉を打って許してください (Cernere でログインした管理者だけが許せます)。\n\n  " << opened.body.at("code").get<std::string>() << "\n\n待っています…\n" << std::flush;
	for (int i = 0; i < kMostPolls; ++i) {
		if (deps.config.sleep) deps.config.sleep(kEveryMs);
		else std::this_thread::sleep_for(std::chrono::milliseconds(kEveryMs));
		const auto told = post("/v1/admin/worker-tokens/requests/collect", Json{{"key", opened.body.at("key")}});
		if (told.status == 0) continue;	//つながらない間は、次に聞く
		if (!told.ok) break;
		const auto state = told.body.value("state", "");
		if (state == "waiting") continue;
		if (state == "approved") {
			if (!told.body.contains("token")) *deps.err << "取り消しました。つながっていれば、もう切れています。\n";
			else {
				*deps.err << "トークンです。もう一度は出せません。期限は " << told.body.value("expiresAt", "") << "。ワーカーの CONCORDIA_WORKER_TOKEN に、秘密として入れてください。\n" << std::flush;
				*deps.out << told.body.at("token").get<std::string>() << "\n";
			}
			return 0;
		}
		*deps.err << (state == "declined" ? std::string("断られました。") : "できませんでした: " + told.body.value("error", "")) << "\n";
		return kRefused;
	}
	*deps.err << "許されないまま、時間が切れました。何も変えていません。\n";
	return kRefused;
}

} // namespace concordia::interfaces
