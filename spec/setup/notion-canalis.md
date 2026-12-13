---
title: Canalis Notion full-text checks
type: feature
id: CC-NOTION-FULLTEXT-01
domain: governance
status: draft
---

# Canalis Notion full-text checks

Human instruction: neco, 2026-11-03, check full text with Canalis before Claude reads every page.
Related Actio task: `fa4a9caf-87cc-4360-b465-2872dc22a38b` (read as open; not marked complete).
Value: UX-CC-PATROL-01. The governance support domain owns change detection and existing Notion map state;
Canalis owns browser extraction. This supports conversations and consultation, not a new core domain.

## Contract

- Read accessible pages through Canalis before any MCP/Claude fetch. Reuse this body, avoiding a second retrieval.
- Hash the full rendered Markdown, title and links before clipping the stored excerpt. Detect edits after byte 6000.
- Do not resummarize unchanged pages, including manual refresh; manual refresh still checks the network source.
- Empty, inaccessible and scroll-limit results are not proof of no change. Explicitly log capability fallback to the
  existing authenticated MCP reader. Missing executable/browser is configuration failure, never silent fallback.
- Keep the old root on collection exceptions; release the browser in finally. Continue checking exclusion rules.
- Keep the seven-day scheduling policy and existing retention on failed acquisition. No new TTL cache or credentials.

## Dependency and communication review (C++ executable, 2026-12-13)

The reader is the Canalis C++ executable (`canalis crawl notion-public --config @<file>`), not the TypeScript
library. `canalis.release.json` pins the Release tag and the sha256 of each platform asset
(`canalis-windows-x64.zip` / `canalis-linux-x64.tar.gz`). `scripts/install-canalis.mjs` (run by bootstrap)
downloads the asset from the GitHub Release, compares it with the pinned sha256 (not the `.sha256` file published
beside it), and unpacks it into `.cache/canalis/<tag>/`. A mismatch fails bootstrap and installs nothing.
Env `CANALIS_BIN` overrides both the download and the lookup (`src/rules/canalis-cli.ts`).
There is no `lib/canalis` submodule, npm install, TypeScript build, Playwright or post-build patch any more.

The executable drives the installed Microsoft Edge or Google Chrome through the DevTools protocol (or the binary in
env `CANALIS_BROWSER`), with a fresh temporary profile and a 1280x720 viewport. Each page is one process, so the
browser is started and closed per page. The config (URL and scroll options only, no secrets) is passed through a
private temporary file that is deleted afterwards. The Windows asset carries the OpenSSL 3 and MSVC runtime DLLs
next to `canalis.exe`; Linux uses the OS `libssl3`.

Scroll completeness is now an upstream option: Cc passes `strictScroll: true`, so Canalis requires two stable
height observations and fails the page when `maxScrolls` is reached. This replaces `scripts/patch-canalis-notion.mjs`.
It does not certify hidden/toggle content that Notion never renders.

Traffic is initiated only during refresh: the selected HTTPS Notion page and its rendered assets, then existing
authenticated Notion MCP only on capability loss. Bootstrap additionally downloads the pinned Release asset from
github.com. Canalis refuses private-network URLs by default.

## Setup and recovery

1. Run the standard repository bootstrap. It installs the pinned Canalis executable after verifying its sha256.
   While `canalis.release.json` has no pinned sha256 for the platform, bootstrap only logs that Notion refresh is
   unavailable (set `CANALIS_BIN` to a locally built `canalis` to use one).
2. Install Microsoft Edge or Google Chrome on the host (no browser download is performed by Cc or Canalis).
3. Deploy through the service's normal review / Excubitor process. Verify a known unchanged page causes zero
   MCP fetch calls and no new summary, and a tail edit updates its fingerprint. Private pages may still require MCP.

Bumping Canalis: change the tag and both sha256 values in `canalis.release.json` together, from the new Release.
Rollback: revert the Cc change; the fingerprint version (`canalis-v1`) is unchanged, so no re-analysis is forced
and no schema migration is needed. No stored knowledge deletion.

## Verification

Registered tests cover tail edits, link/title changes, URL rejection, unchanged manual refresh, capability fallback,
scroll-limit failure, configuration failure (missing executable or browser), failure preservation, the process
boundary (no shell, config file removed, timeout) and the sha256-pinned install (mismatch installs nothing).
On 2026-12-13 one public notion.site page was read end to end through `createCanalisNotionSource` with the
C++ executable built from Canalis `feat/cpp-cutover-a` (Windows). The Release asset download itself is unverified
until the Release with executables is published and its sha256 is pinned.
