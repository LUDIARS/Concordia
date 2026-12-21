export default {
  post(
    result: boolean,
    metadata: string | null,
    options?: { readonly requireExplicitSelf?: boolean },
  ): boolean {
    const requireExplicitSelf = options?.requireExplicitSelf === true;
    if (metadata === null || metadata.trim() === "") {
      return result === !requireExplicitSelf;
    }
    let parsed: unknown;
    try {
      parsed = JSON.parse(metadata);
    } catch {
      return result === false;
    }
    if (!parsed || typeof parsed !== "object" || Array.isArray(parsed)) {
      return result === false;
    }
    const record = parsed as Record<string, unknown>;
    const origin = record.launch_origin;
    const originOk = requireExplicitSelf
      ? origin === "self"
      : (origin === undefined || origin === null || origin === "self");
    const separate = record.account === "separate";
    const nonPersonal = (record.subsidiary_id !== undefined && record.subsidiary_id !== null && record.subsidiary_id !== "")
      || (record.consult_api !== undefined && record.consult_api !== null && record.consult_api !== "");
    return result === (originOk && !separate && !nonPersonal);
  },
};
