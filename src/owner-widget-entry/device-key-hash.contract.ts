export default {
  post(result: string, plaintext: string): boolean {
    if (typeof result !== "string" || !/^[a-f0-9]{64}$/.test(result)) return false;
    if (plaintext && (result === plaintext || result.includes(plaintext))) return false;
    return true;
  },
};
