// Domain: web-access. Isolated receiving policy. Nothing here issues credentials.
#pragma once
#include "operator_identity.hpp"
#include <atomic>
#include <memory>

namespace concordia::web_sso::business {
using Seconds = std::int64_t;
using Link = std::weak_ptr<const void>;
inline bool exact_id(std::string_view s) noexcept {
    return !s.empty() && s.find_first_of("*? \t\n\r") == s.npos && s.find('\0') == s.npos;
}

enum class Surface { none, human, nexus, site };
struct Rule {
    std::string_view scope, audience, action;
    Surface surface;
    bool once;
};
inline constexpr Rule rules[] = {
    {"cc:admin:read","cc","fronts.list",Surface::human,false},
    {"cc:admin:read","cc","joins.list",Surface::human,false},
    {"cc:join:approve","cc","joins.approve",Surface::human,true},
    {"cc:join:deny","cc","joins.deny",Surface::human,true},
    {"cc:join:revoke","cc","joins.revoke",Surface::human,true},
    {"cc:front:approve","cc","fronts.approve",Surface::human,true},
    {"cc:front:stop","cc","fronts.stop",Surface::human,true},
    {"nexus:connect","nexus","connect",Surface::nexus,false},
    {"nexus:read","nexus","read",Surface::nexus,false},
    {"nexus:delegate","nexus","delegate",Surface::nexus,true},
    {"cards:read","cc-front","cards.list",Surface::site,false},
    {"events:read","cc-front","events.list",Surface::site,false},
    {"sessions:read","cc-front","sessions.list",Surface::site,false},
    {"loops:read","cc-front","loops.list",Surface::site,false}
};

struct Subject {
    std::string issuer, user, kind, tenant;
    bool operator==(const Subject&) const = default;
};
struct Session {
    Subject subject;
    std::string project, membership, login_id, revocation;
    Seconds auth_time{}, auth_end{}, session_end{};
    std::int64_t auth_epoch{}, mfa_revision{}, credential_generation{};
    bool operator==(const Session&) const = default;
};
// Use only after project peer authentication. login_id is a receiver-side session
// reference, never the operator token. The current record must come from Cr.
inline bool current_identity(const Session& s, const OperatorTarget& pin, const lapilli::Json& login,
                             const lapilli::Json& current, Seconds now) noexcept {
    if (!matches_operator(pin, login, current, now) || !exact_id(s.login_id) || !exact_id(s.project)) return false;
    try {
        return s.subject == Subject{pin.issuer,pin.user,pin.kind,pin.tenant} &&
            s.project == pin.project && s.membership == pin.role &&
            current.at("revocationGeneration") == s.revocation &&
            current.at("authTime") == s.auth_time && current.at("authExpiresAt") == s.auth_end &&
            current.at("expiresAt") == s.session_end && current.at("authEpoch") == s.auth_epoch &&
            current.at("mfaRevision") == s.mfa_revision &&
            current.at("credentialGeneration") == s.credential_generation;
    } catch (...) { return false; }
}

// resource and constraints identify immutable, versioned server records.
// Neither may be an unverified descriptor supplied by a client.
struct Intent {
    std::string scope, audience, action, recipient, resource, constraints;
    std::uint16_t operation{}, version{};
    bool operator==(const Intent&) const = default;
};
struct Channel {
    std::string service, peer_key;
    std::uint64_t generation{};
    bool operator==(const Channel&) const = default;
};
struct Grant {
    std::string id, consent;
    std::uint64_t consent_revision{};
    Session who;
    Intent intent;
    Channel channel;
    Seconds issued{}, expires{};
    bool operator==(const Grant&) const = default;
};
// Stored registration and the session authenticated by the OAuth adapter.
// The adapter checks state, S256, expiry and per-source data visibility.
struct Site {
    std::string kind, client, origin, redirect;
    bool operator==(const Site&) const = default;
    bool valid() const noexcept {
        constexpr std::string_view path = "/auth-callback.html";
        return kind == "site" && exact_id(client) && exact_id(origin) &&
            origin.starts_with("https://") && origin.size() > 8 &&
            origin.find_first_of("/#@",8) == origin.npos &&
            redirect.size() == origin.size()+path.size() &&
            redirect.starts_with(origin) && redirect.ends_with(path);
    }
};
// Adapter inputs from independent trusted sources, never decoded as one request.
// Prepare afresh before each use. Absence or failure of a check denies access.
struct Evidence {
    Seconds now{};
    OperatorTarget pin;
    lapilli::Json login, verified;
    Session session;
    Grant cr_record;
    std::string consent;
    std::uint64_t consent_revision{};
    Seconds consent_end{};
    Intent approved, requested;
    Channel observed;
    Link receiver;
    Surface surface{};
    Subject owner, consenter;
    Site registered, oauth;
    bool cr_live{}, grant_active{}, active_consent{}, local_permission{}, peer_checked{}, open{};
    bool human_screen{}, step_up_for_intent{}, nexus_route_allowed{}, site_oauth_and_filter{};
};

class Admission final {
    const Grant grant_;
    const Link bound_;
    std::atomic_bool reserved_{false};

    const Rule* check(const Evidence& e) const noexcept {
        const auto& g = grant_;
        const auto& i = g.intent;
        const auto& c = g.channel;
        if (!e.cr_live || !e.grant_active || !e.active_consent || !e.local_permission || !e.peer_checked || !e.open ||
            !exact_id(g.id) || !(e.cr_record == g) || !(e.session == g.who) ||
            !current_identity(e.session,e.pin,e.login,e.verified,e.now) ||
            !exact_id(g.consent) || e.consent != g.consent || !g.consent_revision ||
            e.consenter != g.who.subject || e.consent_revision != g.consent_revision || g.issued < g.who.auth_time ||
            e.now < g.issued || e.now >= g.expires || g.expires > g.who.session_end ||
            g.expires > e.consent_end || i != e.approved || i != e.requested ||
            !exact_id(i.recipient) || !exact_id(i.resource) || !exact_id(i.constraints) ||
            !i.operation || !i.version || !exact_id(c.service) || !exact_id(c.peer_key) ||
            !c.generation || c != e.observed) return nullptr;
        const auto a = bound_.lock(), b = e.receiver.lock();
        if (!a || !b || a != b || a.owner_before(b) || b.owner_before(a)) return nullptr;
        for (const auto& r : rules) {
            if (i.scope != r.scope || i.audience != r.audience || i.action != r.action ||
                e.surface != r.surface) continue;
            if (g.expires - g.issued > (r.once ? 30 : 60) ||
                (r.once && !e.step_up_for_intent)) return nullptr;
            if (r.surface == Surface::human && (!e.human_screen || e.owner != g.who.subject)) return nullptr;
            if (r.surface == Surface::nexus && (!e.nexus_route_allowed || e.owner != g.who.subject)) return nullptr;
            if (r.surface == Surface::site && (!e.site_oauth_and_filter || !e.registered.valid() ||
                e.registered.client != i.recipient || e.oauth != e.registered)) return nullptr;
            return &r;
        }
        return nullptr;
    }
public:
    // One canonical entry per grant ID. A local reservation is not a DB commit.
    Admission(Grant g, Link bound) : grant_(std::move(g)), bound_(std::move(bound)) {}
    [[nodiscard]] bool permits_nonmutating_intent(const Evidence& e) const noexcept {
        const auto* r = check(e);
        return r && !r->once;
    }
    [[nodiscard]] bool try_reserve_change(const Evidence& e) noexcept {
        const auto* r = check(e);
        return r && r->once && !reserved_.exchange(true);
    }
};
} // namespace concordia::web_sso::business
