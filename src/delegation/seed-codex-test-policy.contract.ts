import type { CreateTemplateInput } from "../db/delegation-repo.js";

export const SCOPED_TEST_INSTRUCTION =
  "- Add or update test coverage when the change needs it. Run the tests for the files you changed and the tests directly affected by them locally before submitting. Do not run the full suite, start or restart services, or touch live configuration unless the user explicitly requested it.";

export const LEGACY_TEST_INSTRUCTION =
  "- Add or update test coverage when the change needs it, but do not run tests unless the user explicitly requested them.";

export default {
  post(templates: CreateTemplateInput[]): boolean {
    return ["sol", "luna", "luna-xhigh"].every((callName) => {
      const lines = templates.find((template) => template.call_name === callName)?.prompt_template.split("\n");
      return lines?.includes(SCOPED_TEST_INSTRUCTION) === true && !lines.includes(LEGACY_TEST_INSTRUCTION);
    });
  },
};
