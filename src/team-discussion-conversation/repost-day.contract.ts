export default {
  post(matches: boolean, through: string, day: string): boolean {
    const start = Date.parse(`${day}T04:00:00.000+09:00`);
    if (!/^[1-9]\d{0,19}$/.test(through)) return !matches;
    const id = BigInt(through);
    if (id >= 2n ** 64n) return !matches;
    const timestamp = Number(id / 4_194_304n) + 1_420_070_400_000;
    return matches === (start <= timestamp && timestamp < start + 86_400_000);
  },
};
