/** reaper-node-only-C-1 observation predicate for classifyKind. */
const NODE = new Set(["node", "node.exe", "nodejs"]);
const NATIVE_LICTOR = new Set(["lictor", "lictor.exe", "lictor-cpp", "lictor-cpp.exe"]);
function head(cmd: string): string {
  const t = cmd.trimStart();
  if (t.startsWith('"')) {
    const end = t.indexOf('"', 1);
    return end < 0 ? t.slice(1) : t.slice(1, end);
  }
  return t.match(/^\S+/)?.[0] ?? "";
}
function base(path: string): string {
  return (path.split(/[\\/]/).pop() ?? "").toLowerCase();
}
export default {
  post(result: string | null, cmd: string, imageName?: string | null): boolean {
    if (result === null) return true;
    const exe = base(head(cmd));
    if (NATIVE_LICTOR.has(exe)) return result === "lictor" && (!imageName || NATIVE_LICTOR.has(base(imageName)));
    return NODE.has(exe) && (!imageName || NODE.has(base(imageName)));
  },
};
