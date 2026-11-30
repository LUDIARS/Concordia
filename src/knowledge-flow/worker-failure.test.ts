import { expect, it } from "vitest";
import { describeWorkerFailure } from "./worker-failure.js";

it("shows the failure kind and message on one line", () => {
    const error = new TypeError("Cc HTTP 404\nat /v1/knowledge-flow");
    expect(describeWorkerFailure("Knowledge flow worker", error)).toBe("Knowledge flow worker: TypeError: Cc HTTP 404 at /v1/knowledge-flow\n");
});

it("hides credentials that appear in the message", () => {
    const line = describeWorkerFailure("Knowledge flow worker", new Error("request failed with Authorization: Bearer abcdefgh12345678"));
    expect(line).toContain("Bearer [REDACTED]");
    expect(line).not.toContain("abcdefgh12345678");
});

it("does not print arbitrary thrown values", () => {
    expect(describeWorkerFailure("Memoria publication", { token: "secret-value" })).toBe("Memoria publication: unknown failure\n");
});
