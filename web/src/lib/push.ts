import { api } from "../api.js";
import { clientId } from "./client-id.js";

export { clientId };

/** @implements spec/feature/session-message-webui-chat.md §1.4 */
export async function subscribePush(): Promise<void> {
  if (!("serviceWorker" in navigator) || !("Notification" in window) || !("PushManager" in window)) {
    throw new Error("このブラウザは Web Push に対応していません");
  }
  await navigator.serviceWorker.register("/sw.js");
  const registration = await navigator.serviceWorker.ready;
  const permission = await Notification.requestPermission();
  if (permission !== "granted") throw new Error("通知が許可されていません");
  const { public_key } = await api.pushPublicKey();
  const subscription = await registration.pushManager.getSubscription()
    ?? await registration.pushManager.subscribe({
      userVisibleOnly: true,
      applicationServerKey: decodeVapidKey(public_key),
    });
  await api.pushSubscribe(clientId(), subscription.toJSON());
}

/**
 * すでに購読しているブラウザの購読を送り直す。 Cc は購読した人を覚え、 持ち主のある管制カードを本人にだけ知らせるので、
 * 別の人が入り直したときに宛先を今の人へ合わせる。 許可は求めず、 届かなくても画面には出さない。
 */
export async function renewPushSubscription(): Promise<boolean> {
  if (!("serviceWorker" in navigator) || !("Notification" in window) || Notification.permission !== "granted") return false;
  try {
    const registration = await navigator.serviceWorker.getRegistration("/sw.js");
    const subscription = await registration?.pushManager.getSubscription();
    if (!subscription) return false;
    await api.pushSubscribe(clientId(), subscription.toJSON());
    return true;
  } catch {
    // 知らせは補助なので、 画面の表示を止めない。 次に開いたときにまた送る。
    return false;
  }
}

function decodeVapidKey(value: string): Uint8Array<ArrayBuffer> {
  const padded = value + "=".repeat((4 - value.length % 4) % 4);
  const binary = atob(padded.replace(/-/g, "+").replace(/_/g, "/"));
  const bytes = new Uint8Array(binary.length);
  for (let index = 0; index < binary.length; index += 1) {
    bytes[index] = binary.charCodeAt(index);
  }
  return bytes;
}
