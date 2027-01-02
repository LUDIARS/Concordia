// Domain: web-access
#include "web_sso/cernere_link.hpp"

#include <lapilli/url.hpp>

namespace concordia::web_sso {

using lapilli::Json;

namespace {

constexpr std::int64_t kConnectUrlMs = 10LL * 60 * 1000;
constexpr std::size_t kMaxAnswer = 64u << 10;

std::string text_of(const Json& object, const char* key) {
	if (!object.is_object()) return "";
	const auto it = object.find(key);
	return it != object.end() && it->is_string() ? it->get<std::string>() : "";
}

} // namespace

CernereLink::CernereLink(lapilli::sqlite::Database db, shared::SecretBox box, Options options) : store_(std::move(db), std::move(box)), options_(std::move(options)) {
	if (!options_.fetch) options_.fetch = [](const lapilli::http::ClientRequest& request) { return lapilli::http::try_fetch(request); };
	if (!options_.log) options_.log = [](const std::string&) {};
	if (const auto kept = store_.load(options_.place)) use(*kept, open(*kept));
}

CernereLink::~CernereLink() { close(); }

std::shared_ptr<CernereProjectChannel> CernereLink::open(const LinkCredentials& credentials) const {
	ProjectChannelOptions channel;
	channel.cernere_url = options_.place.cernere_url;
	channel.client_id = credentials.client_id;
	channel.client_secret = credentials.client_secret;
	channel.timeout = options_.timeout;
	channel.fetch = options_.fetch;
	return std::make_shared<CernereProjectChannel>(std::move(channel));
}

void CernereLink::use(const LinkCredentials& credentials, std::shared_ptr<CernereProjectChannel> next) {
	{
		const std::lock_guard lock(mutex_);
		next.swap(channel_);
		project_key_ = credentials.project_key;
		client_id_ = credentials.client_id;
		linked_by_ = credentials.linked_by;
		linked_ = true;
	}
	if (next) next->close();
}

bool CernereLink::is_linker(const std::string& user_id) const {
	const std::lock_guard lock(mutex_);
	return linked_ && !linked_by_.empty() && user_id == linked_by_;
}

std::string CernereLink::project_key() const {
	const std::lock_guard lock(mutex_);
	return project_key_;
}

std::shared_ptr<CernereProjectChannel> CernereLink::channel() {
	const std::lock_guard lock(mutex_);
	if (!linked_ || !channel_) throw CernereRejected("not linked to Cernere");
	return channel_;
}

Json CernereLink::ask(const std::string& action, const Json& payload) {
	const auto used = channel();
	try {
		return used->request("operator", action, payload);
	} catch (const CernereCredentialsRefused&) {
		const std::lock_guard lock(mutex_);
		if (channel_ == used && linked_.exchange(false)) options_.log("Cernere refused the credentials of this Concordia; the next login links it again");
		throw CernereRejected("Cernere refused the credentials of this Concordia");
	}
}

Json CernereLink::call(const std::string& method, const std::string& path, const Json& body) {
	lapilli::http::ClientRequest request;
	request.method = method;
	request.url = options_.place.cernere_url + path;
	if (!body.is_null()) {
		request.headers.emplace_back("content-type", "application/json");
		request.body = lapilli::json::stringify(body);
	}
	request.connect_timeout = options_.timeout;
	request.timeout = options_.timeout;
	request.max_body = kMaxAnswer;
	const auto response = options_.fetch(request);
	if (!response) throw CernereUnavailable("Cernere unreachable");
	if (response->status == 404) throw CernereLinkUnsupported("Cernere does not offer the automatic link");
	if (response->status == 401 || response->status == 403 || response->status == 409) throw CernereRejected("Cernere refused to link (" + std::to_string(response->status) + ")");
	const auto answer = response->ok() ? lapilli::json::try_parse(response->body) : std::nullopt;
	if (!answer || !answer->is_object()) throw CernereUnavailable("Cernere did not answer the link (" + std::to_string(response->status) + ")");
	return *answer;
}

std::string CernereLink::login_url(const std::string& state, const std::string& code_challenge) {
	std::string base, client_id;
	{
		const std::lock_guard lock(mutex_);
		if (options_.now_ms() < connect_url_until_) base = connect_url_;
		if (linked_) client_id = client_id_;
	}
	if (base.empty()) {
		base = text_of(call("GET", "/api/auth/service-connect/about", nullptr), "connectUrl");
		//人のブラウザを送る先。暗号化していない所へは送らない
		const auto parsed = lapilli::url::parse(base);
		if (!parsed || parsed->protocol != "https:" || !parsed->search.empty() || !parsed->hash.empty()) throw CernereUnavailable("Cernere answered no usable address for the login");
		const std::lock_guard lock(mutex_);
		connect_url_ = base;
		connect_url_until_ = options_.now_ms() + kConnectUrlMs;
	}
	lapilli::url::QueryList query{{"service", "concordia"}, {"host", options_.place.public_host}, {"state", state}, {"code_challenge", code_challenge}};
	if (!client_id.empty()) query.emplace_back("client_id", client_id);
	return base + "?" + lapilli::url::serialize_query(query);
}

LinkCredentials CernereLink::redeem(const std::string& code, const std::string& verifier, std::string& login_code) {
	const Json given = call("POST", "/api/auth/service-connect/redeem", Json{{"code", code}, {"codeVerifier", verifier}, {"host", options_.place.public_host}});
	LinkCredentials out{text_of(given, "projectKey"), text_of(given, "clientId"), text_of(given, "clientSecret"), {}};
	login_code = text_of(given, "loginCode");
	if (out.project_key.empty() || out.client_id.empty() || out.client_secret.empty() || login_code.empty()) throw CernereUnavailable("Cernere returned incomplete credentials");
	return out;
}

LoginResult CernereLink::finish(const std::string& code, const std::string& verifier, bool first) {
	std::string login_code = code;
	if (first) {
		const std::lock_guard finish_lock(finish_mutex_);
		store_.begin_exchange(options_.place);
		LinkCredentials credentials;
		try {
			credentials = redeem(code, verifier, login_code);
		} catch (const CernereRejected&) {
			store_.definitely_refused();
			throw;
		}
		//だれがつないだかは、ログインして初めて分かる。分からないままつながった状態は残さない (次のログインでつなぎ直しになる)
		auto next = open(credentials);
		LoginResult result;
		try {
			result = entered(next->request("operator", "login", Json{{"code", login_code}, {"codeVerifier", verifier}}), credentials.project_key);
			if (result.session.user_id != options_.place.owner_id) throw CernereRejected("Cernere login is not the link owner");
			credentials.linked_by = result.session.user_id;
			credentials = store_.save(options_.place, std::move(credentials), options_.now_ms());
		} catch (const CernereRejected&) {
			// A definite reply to both requests, not a lost commit response.
			next->close();
			store_.definitely_refused();
			throw;
		} catch (const std::exception&) {
			next->close();
			throw;
		}
		use(credentials, std::move(next));
		options_.log("linked to Cernere as " + project_key());
		const std::lock_guard start_lock(start_mutex_);
		auto starts = std::move(waiting_);
		waiting_.clear();
		for (const auto& start : starts) {
			if (closed_) break;
			try {
				start();
			} catch (const std::exception& error) {
				options_.log(std::string("could not open after linking to Cernere: ") + error.what());
			}
		}
		return result;
	}
	return entered(ask("login", Json{{"code", login_code}, {"codeVerifier", verifier}}), project_key());
}

LoginResult CernereLink::entered(const Json& result, const std::string& project_key) {
	const auto token = text_of(result, "operatorToken");
	if (token.empty()) throw CernereRejected("Cernere returned no operator token");
	return {token, session_of(result.contains("session") ? result.at("session") : Json(), project_key)};
}

EnterpriseSession CernereLink::session_of(const Json& value, const std::string& project_key) {
	// Cr #232 proves identity only. Never translate its scope into legacy Cc admin.
	if (value.contains("scope") || value.contains("issuer") || value.contains("tenantKind") ||
	    value.contains("revocationGeneration")) throw CernereUnavailable("Separate Cc authorization required");
	EnterpriseSession session;
	session.user_id = text_of(value, "userId");
	session.project_key = text_of(value, "projectKey");
	//この入り方は組織を見ない。Cernere の管理者だけが入る
	session.organization_id = "cernere";
	session.organization_role = text_of(value, "role");
	if (value.is_object() && value.contains("expiresAt") && value.at("expiresAt").is_number()) session.expires_at = value.at("expiresAt").get<double>();
	if (session.user_id.empty() || session.expires_at == 0 || session.project_key != project_key || session.organization_role != "admin") {
		throw CernereRejected("Cernere returned an unusable operator session");
	}
	return session;
}

LoginResult CernereLink::login(const std::string&) { throw CernereRejected("this Concordia is opened by the Cernere login"); }

EnterpriseSession CernereLink::verify(const std::string& token) { return session_of(ask("verify", Json{{"operatorToken", token}}), project_key()); }

void CernereLink::when_linked(std::function<void()> start) {
	const std::lock_guard lock(start_mutex_);
	if (closed_) return;
	if (linked_) start();
	else waiting_.push_back(std::move(start));
}

void CernereLink::close() {
	{
		const std::lock_guard lock(start_mutex_);
		closed_ = true;
		waiting_.clear();
	}
	std::shared_ptr<CernereProjectChannel> last;
	{
		const std::lock_guard lock(mutex_);
		last = channel_;
	}
	if (last) last->close();
}

} // namespace concordia::web_sso
