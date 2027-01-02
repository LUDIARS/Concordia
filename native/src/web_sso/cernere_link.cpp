// Domain: web-access
#include "web_sso/cernere_link.hpp"

#include <lapilli/url.hpp>
#include <lapilli/crypto.hpp>
#include "web_sso/operator_identity.hpp"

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

// A protected local decision about a single page. It conveys no API or admin privileges.
OperatorTarget screen_target(const Json& a, const LinkPlace& place, std::int64_t now) {
    const auto user = text_of(a, "userId"), issuer = text_of(a, "issuer");
    const auto kind = text_of(a, "tenantKind"), tenant = text_of(a, "tenantId");
    const auto origin = lapilli::url::parse(issuer);
    if (!a.is_object() || a.size() != 7 || !origin || origin->origin() != issuer || origin->protocol != "https:" ||
        user != place.owner_id || !operator_uuid(user) || text_of(a,"host") != place.public_host ||
        text_of(a,"scope") != "cc:screen:fronts" || !a.contains("expiresAt") || !a.at("expiresAt").is_number_integer() ||
        a.at("expiresAt").get<std::int64_t>() <= now || !operator_uuid(tenant) ||
        !((kind == "personal" && tenant == user) || kind == "organization"))
        throw CernereRejected("Missing or expired owner page approval");
    return {issuer, user, "concordia-" + lapilli::crypto::sha256_hex(place.public_host).substr(0,10),
            kind, tenant, kind == "organization" ? "owner" : ""};
}

} // namespace

CernereLink::CernereLink(lapilli::sqlite::Database db, shared::SecretBox box, Options options) : store_(std::move(db), std::move(box)), options_(std::move(options)) {
	if (options_.screen_approval) (void)screen_target(*options_.screen_approval, options_.place, options_.now_ms()/1000);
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
	channel.operator_connection = options_.screen_approval.has_value();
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
	if (options_.screen_approval) (void)screen_target(*options_.screen_approval, options_.place, options_.now_ms()/1000);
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
		if (options_.screen_approval && parsed->origin() != text_of(*options_.screen_approval,"issuer"))
            throw CernereUnavailable("Unexpected login origin");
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
		if (options_.screen_approval) (void)screen_target(*options_.screen_approval, options_.place, options_.now_ms()/1000);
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
			result = entered(next->request("operator", "login", Json{{"code", login_code}, {"codeVerifier", verifier}}), credentials.project_key, next);
			if (result.session.user_id != options_.place.owner_id) throw CernereRejected("Cernere login is not the link owner");
			credentials.linked_by = result.session.user_id;
			credentials = store_.save(options_.place, std::move(credentials), options_.now_ms());
		} catch (const CernereRejected&) {
			// A definite reply to both requests, not a lost commit response.
			next->close();
            if (!options_.screen_approval) store_.definitely_refused();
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
	if (options_.screen_approval) {
        const std::lock_guard finish_lock(finish_mutex_);
        auto kept = store_.load(options_.place);
        if (!linked_ || !kept) throw CernereRejected("Missing owner link");
        auto next = open(*kept);
        auto result = entered(next->request("operator", "login", Json{{"code", login_code}, {"codeVerifier", verifier}}),
                              kept->project_key, next);
        use(*kept, std::move(next));
        return result;
    }
    return entered(ask("login", Json{{"code", login_code}, {"codeVerifier", verifier}}), project_key(), nullptr);
}

LoginResult CernereLink::entered(const Json& result, const std::string& project_key, const std::shared_ptr<CernereProjectChannel>& used) {
	const auto token = text_of(result, "operatorToken");
	if (token.empty()) throw CernereRejected("Cernere returned no operator token");
	if (options_.screen_approval) {
        if (!used || !result.contains("session")) throw CernereRejected("Missing scoped session");
        const auto& login = result.at("session");
        const auto current = used->request("operator", "verify", Json{{"operatorToken", token}});
        auto session = check_screen(login, current, project_key);
        const std::lock_guard lock(mutex_);
        screen_ = ScreenSession{lapilli::crypto::random_hex(32), token, login, used};
        return {screen_->cookie, std::move(session)};
    }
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

EnterpriseSession CernereLink::check_screen(const Json& login, const Json& current, const std::string& project) const {
    const auto now = options_.now_ms()/1000;
    const auto target = screen_target(*options_.screen_approval, options_.place, now);
    if (target.project != project || !matches_operator(target, login, current, now))
        throw CernereRejected("Operator does not match approved owner");
    const auto end = std::min(login.at("expiresAt").get<std::int64_t>(), options_.screen_approval->at("expiresAt").get<std::int64_t>());
    return {target.user, target.project, target.tenant, "cc:screen:fronts", static_cast<double>(end)};
}

EnterpriseSession CernereLink::verify(const std::string& token) {
    if (!options_.screen_approval) return session_of(ask("verify", Json{{"operatorToken", token}}), project_key());
    const auto used = channel();
    const auto read = [&]() {
        const std::lock_guard lock(mutex_);
        if (!linked_ || channel_ != used || !screen_ || used != screen_->channel.lock() ||
            !lapilli::crypto::constant_time_equal(token, screen_->cookie))
            throw CernereRejected("Page session ended");
        return *screen_;
    };
    const auto active = read();
    try {
        const auto current = used->request("operator", "verify", Json{{"operatorToken",active.token}});
        auto session = check_screen(active.login, current, project_key());
        if (!is_linker(session.user_id)) throw CernereRejected("Owner changed");
        (void)read();
        return session;
    } catch (...) {
        const std::lock_guard lock(mutex_);
        if (screen_ && used == screen_->channel.lock()) screen_.reset();
        throw;
    }
}

JoinStep CernereLink::check_join(const std::string& cookie, const std::string& id, const std::string& request_id) {
    if (!options_.screen_approval) throw CernereRejected("Owner screen required");
    const auto used = channel();
    const auto active = [&] {
        const std::lock_guard lock(mutex_);
        if (!linked_ || channel_ != used || !screen_ || used != screen_->channel.lock() ||
            !lapilli::crypto::constant_time_equal(cookie, screen_->cookie))
            throw CernereRejected("Page session ended");
        return *screen_;
    }();
    const bool begin = request_id.empty();
    const auto ref = begin ? lapilli::crypto::random_hex(16) : request_id;
    const auto result = used->request("operator", begin ? "join_begin" : "join_consume",
        Json{{"operatorToken",active.token},{"joinId",id},{"requestId",ref},{"scope","cc:join:approve"},
            {"host",options_.place.public_host},{"action","joins.approve"},{"aud","cc"}});
    // Never accept the result after a sign-out, link change or replaced connection.
    (void)verify(cookie);
    const std::lock_guard lock(mutex_);
    if (!linked_ || channel_ != used || !screen_ || used != screen_->channel.lock() ||
        !lapilli::crypto::constant_time_equal(cookie, screen_->cookie)) throw CernereRejected("Page session ended");
    return join_decision(result, active.login, options_.place.public_host, id, ref, begin, options_.now_ms()/1000);
}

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
		screen_.reset();
        last = channel_;
	}
	if (last) last->close();
}

} // namespace concordia::web_sso
