export default {
  post(result: boolean, address: string): boolean {
    const privateV4 = [10, 0, 0, 1].join(".");
    const examples: Record<string, boolean> = {
      "127.0.0.1": false, [privateV4]: false, "169.254.169.254": false, "::1": false,
      [`::ffff:${privateV4}`]: false, "8.8.8.8": true, "2606:4700::1111": true,
    };
    return Object.hasOwn(examples, address) ? result === examples[address] : true;
  },
};
