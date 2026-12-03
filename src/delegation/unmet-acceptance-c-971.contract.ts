import type { planUnmetAcceptance } from "./unmet-acceptance.js";

export default {
  post(result: ReturnType<typeof planUnmetAcceptance>, ...[reported, observed]: Parameters<typeof planUnmetAcceptance>): boolean {
    return result.work.every(item => observed.some(entry => entry.criterion === item.criterion && !entry.met
      && /^violated: calls \d+, observed \d+, violations [1-9]\d* \[/.test(entry.note ?? "")))
      && result.work.length + result.waiting.length === reported.filter(item => !item.met).length;
  },
};
