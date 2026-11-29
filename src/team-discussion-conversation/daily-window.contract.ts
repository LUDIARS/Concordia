interface Window {
  date: string;
  start: number;
  end: number;
}

export default {
  post(window: Window, postedAt: number): boolean {
    const formatter = new Intl.DateTimeFormat("en-CA", {
      timeZone: "Asia/Tokyo", year: "numeric", month: "2-digit", day: "2-digit",
    });
    const hour = new Intl.DateTimeFormat("en-GB", {
      timeZone: "Asia/Tokyo", hour: "2-digit", hourCycle: "h23",
    });
    return window.start <= postedAt && postedAt < window.end
      && window.end - window.start === 86_400_000
      && hour.format(window.start) === "04" && hour.format(window.end) === "04"
      && new Date(window.start).getUTCMinutes() === 0
      && new Date(window.start).getUTCSeconds() === 0
      && new Date(window.start).getUTCMilliseconds() === 0
      && window.date === formatter.format(window.start);
  },
};
