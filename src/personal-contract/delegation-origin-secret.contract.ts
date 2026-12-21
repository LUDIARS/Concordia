export default {
  post(
    result: string,
    input: {
      readonly requestOrigin: string;
      readonly subsidiaryId: string | null | undefined;
      readonly parentMetadata: string | null | undefined;
      readonly enforceSessionSecret?: boolean;
      readonly parentSecretVerified?: boolean;
    },
  ): boolean {
    if (input.requestOrigin !== "self-automation") {
      return result === input.requestOrigin;
    }
    if (input.subsidiaryId && input.subsidiaryId.trim()) {
      return result === "self-automation";
    }
    if (input.parentMetadata === undefined) {
      return result === "self-automation";
    }
    if (input.enforceSessionSecret === true && input.parentSecretVerified !== true) {
      return result === "self-automation";
    }
    return result === "self" || result === "self-automation";
  },
};
