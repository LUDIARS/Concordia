export default {
  post(result: boolean, postedAt: number, now: number): boolean {
    const ageHours = (now - postedAt) / 3_600_000;
    return result === (ageHours >= 0 && ageHours <= 24);
  },
};
