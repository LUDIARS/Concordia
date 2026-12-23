/** このブラウザで管制カードの知らせ (Web Push) を受け取る。 持ち主のあるカードは、 受け取ると決めた本人にだけ届く。 */
import { useState } from "react";
import { subscribePush } from "../../lib/push.js";

export function PushToggle() {
  const [state, setState] = useState<"idle" | "busy" | "on">("idle");
  const [error, setError] = useState("");
  const subscribe = async () => {
    setError("");
    setState("busy");
    try {
      await subscribePush();
      setState("on");
    } catch (cause) {
      setState("idle");
      setError(cause instanceof Error ? cause.message : String(cause));
    }
  };
  return <>
    {error && <span role="alert" className="text-sm text-red-400">{error}</span>}
    <button type="button" disabled={state !== "idle"} onClick={() => { void subscribe(); }}
      className="rounded border border-border px-3 py-1.5 text-sm hover:bg-surface disabled:opacity-60">
      {state === "on" ? "知らせを受け取ります" : "カードの知らせを受け取る"}
    </button>
  </>;
}
