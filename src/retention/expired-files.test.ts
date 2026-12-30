import { describe, expect, it } from "vitest";

import { archiveFileTimestamp, selectExpiredArchiveFiles } from "./expired-files.js";

const day = 24 * 60 * 60 * 1000;

describe("archiveFileTimestamp", () => {
  it("reads the local write time from a log-archive zip name", () => {
    expect(archiveFileTimestamp("log-archive", "transcript_logs-20260820-101500-123.zip"))
      .toBe(new Date(2026, 7, 20, 10, 15, 0).getTime());
    expect(archiveFileTimestamp("log-archive", "transcript_logs-20260820-101500-123-2.zip"))
      .toBe(new Date(2026, 7, 20, 10, 15, 0).getTime());
    expect(archiveFileTimestamp("log-archive", "session_stats-20261011-010203.zip"))
      .toBe(new Date(2026, 9, 11, 1, 2, 3).getTime());
  });

  it("reads the last-activity day (UTC) from a channel archive name", () => {
    expect(archiveFileTimestamp("channel-archive", "作業-ch-123456789012345678-2026-08-20.md")).toBe(Date.UTC(2026, 7, 20));
  });

  it("returns null for names it cannot read, including impossible dates", () => {
    expect(archiveFileTimestamp("log-archive", "notes.zip")).toBeNull();
    expect(archiveFileTimestamp("log-archive", "rules_log-20260231-000000-000.zip")).toBeNull();
    expect(archiveFileTimestamp("channel-archive", "readme.md")).toBeNull();
  });
});

describe("selectExpiredArchiveFiles", () => {
  const now = new Date(2026, 11, 6, 2, 0, 0).getTime();
  const cutoff = now - 30 * day;

  it("selects only archives older than the cutoff, by the time in the name first", () => {
    const expired = selectExpiredArchiveFiles("log-archive", [
      { name: "transcript_logs-20261001-010000-000.zip", isFile: true, mtimeMs: now },
      { name: "transcript_logs-20261201-010000-000.zip", isFile: true, mtimeMs: 0 },
    ], cutoff);
    expect(expired).toEqual(["transcript_logs-20261001-010000-000.zip"]);
  });

  it("falls back to mtime when the name has no time", () => {
    expect(selectExpiredArchiveFiles("log-archive", [
      { name: "manual.zip", isFile: true, mtimeMs: cutoff - 1 },
      { name: "fresh.zip", isFile: true, mtimeMs: cutoff + 1 },
    ], cutoff)).toEqual(["manual.zip"]);
  });

  it("never selects directories or files with another extension", () => {
    expect(selectExpiredArchiveFiles("channel-archive", [
      { name: "old-1-2026-01-01.md", isFile: false, mtimeMs: 0 },
      { name: "old-1-2026-01-01.txt", isFile: true, mtimeMs: 0 },
      { name: "old-1-2026-01-01.md", isFile: true, mtimeMs: 0 },
    ], cutoff)).toEqual(["old-1-2026-01-01.md"]);
  });
});

describe("delegation-prompt files", () => {
  it("are judged by mtime because the name (uuid) carries no time", () => {
    expect(archiveFileTimestamp("delegation-prompt", "2026-01-01.md")).toBeNull();
    const entries = [
      { name: "0f1e2d3c-old.md", isFile: true, mtimeMs: 100 },
      { name: "0f1e2d3c-new.md", isFile: true, mtimeMs: 5_000 },
      { name: "notes.txt", isFile: true, mtimeMs: 100 },
    ];
    expect(selectExpiredArchiveFiles("delegation-prompt", entries, 1_000)).toEqual(["0f1e2d3c-old.md"]);
  });
});
