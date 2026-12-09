---
type: feature
title: "Concordia platform identity and trust boundaries"
service: concordia
domain:
  - discord-chat-relay
  - line-webhook-relay
  - web-access
status: implemented
updated: 2026-07-24
related:
  - ./develop-confirm-flow.md
  - ../setup/spawn.md
  - ../interface/service-schema.md
---

# Concordia platform identity and trust boundaries

> 所属ドメイン: [`discord-chat-relay`](../domains/discord-chat-relay.domain.json) · [`line-webhook-relay`](../domains/line-webhook-relay.domain.json) · [`web-access`](../domains/web-access.domain.json)

Concordia HTTP is an internal loopback API. It does not use a shared admin
service token: such a token identifies a process path, not the human who
triggered a launch, and requiring it broke Web UI, worker, and MCP delegation.
Non-loopback bind is rejected. The Web UI is exposed only behind AccessControl,
where every admitted user is an administrator.

Discord and Slack launch authorization happens at their authenticated platform
adapters. Gateway / Socket Mode supplies the triggering platform user ID.
Spawn and delegation require that user ID to hold the `session_spawn`
capability in the staff roster (`staff_members`, see
[staff-roster.md](staff-roster.md)). Since 2026-10-03 its minimum role is
ヒラ社員, so any identified user may launch without approval. The monthly budgets were
removed (B10); organisation-key spending and concurrent sessions are bounded by
[org-key-budget.md](org-key-budget.md). A missing ID or an uninjected
permission checker still denies the launch (fail-closed). The reaction workflow switch does not bypass
or disable this launch check.

Internal callers such as the delegation MCP server and chat worker use the
loopback API directly. Caller-provided `triggered_by` metadata is correlation
data, not authentication, and must never be used to bypass platform ingress.

Cc-spawned sessions use `CONCORDIA_SPAWN_ID` as a one-time enrollment value.
An unknown or consumed value is rejected instead of degrading to an unowned
session. A WebSocket that claims `?session=<id>` must also provide the matching
`?enrollment=<CONCORDIA_SPAWN_ID>`; observer sockets may omit both.

The enrollment requirement applies to sessions that actually carry that secret.
Only Cc-spawned sessions are issued one, so a session registered outside a Cc
spawn (a manually started Lictor session) has nothing to present. Demanding
enrollment there is unsatisfiable: the socket is closed with 1008, the client
treats that as terminal and stops reconnecting, `last_seen_at` goes stale, and
the sweeper reaps a live session as lost. A claim on a session with a recorded
spawn id still requires the matching value. An unknown session or malformed
metadata is rejected rather than being treated as a session without enrollment.

The claim check is implemented in `src/api/ws.ts` (`classifySessionClaim`, with
`sessionEnrollmentMatches` kept as the boolean view of the same verdict).
The rejection is reported as one of two distinct reasons. `unknown session id`
means no such session row exists — a wrong destination, not an authentication
failure, and retrying can never succeed. `invalid session enrollment` means the
row exists but the secret did not match (malformed metadata is folded into this
side so corruption never degrades into an unauthenticated accept). Splitting the
reasons tells apart a client naming a non-Concordia id from a genuine takeover
attempt. It does reveal session existence to a caller that lacks the enrollment;
that is acceptable only because this API is loopback-only and every admitted
caller is already an administrator. Do not expose this endpoint beyond loopback
without collapsing the two reasons back into one.

Process ownership is `(instance_id, generation)`, not PID. Each start receives
a random instance id and a monotonically increasing generation. External stop
requests must echo both values and stale ownership fails with
`ownership_mismatch`. Lost-session reaping additionally requires the one-time
spawn id and a matching `start_iso` process generation before PID kill is
eligible.
