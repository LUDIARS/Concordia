import {afterAll,describe,it,expect,vi} from "vitest";
import {EventEmitter} from "node:events";
import type {Server as HttpServer} from "node:http";
import {attachWsServer} from "./ws.js";
import {TaskflowRuntime,type TaskflowRuntimeDeps} from "../taskflow/runtime.js";
import {eventBus,type ConcordiaEvent} from "../events.js";
import {isAutomaticContinuationSource} from "../control/automatic-continuation-policy.js";

interface MockSocket extends EventEmitter {readyState:number;send:ReturnType<typeof vi.fn>}
interface MockServer {clients:Set<MockSocket>;emit:(type:string,...args:unknown[])=>void}
// The registered suite shares its module cache (isolate: false). If another file already loaded
// ./ws.js with the real "ws", the mock below would not apply; reload so ws.js binds to the mock.
const transport=vi.hoisted(()=>{vi.resetModules();return {server:null as MockServer | null};});
vi.mock("ws",()=>({
  WebSocket:{OPEN:1},
  WebSocketServer:class {
    clients=new Set<MockSocket>();
    handlers=new Map<string,Array<(...args:unknown[])=>void>>();
    constructor(){transport.server=this;}
    on(type:string,handler:(...args:unknown[])=>void){const handlers=this.handlers.get(type) ?? [];handlers.push(handler);this.handlers.set(type,handlers);}
    emit(type:string,...args:unknown[]){for(const handler of this.handlers.get(type) ?? []) handler(...args);}
    close(){for(const socket of this.clients) socket.emit("close");this.clients.clear();}
  },
}));
// This test observes the real TaskflowRuntime event dispatch, not its DB policy.
vi.mock("../taskflow/completion-blackbox.js",()=>({CompletionBlackbox:class {}}));
// The same shared cache would hand these mocks to later files (ws.WebSocket={OPEN:1} breaks
// `new WebSocket`, and TaskflowRuntime would keep the stub blackbox). Drop them and the modules bound to them.
afterAll(()=>{vi.doUnmock("ws");vi.doUnmock("../taskflow/completion-blackbox.js");vi.resetModules();});

class Client extends EventEmitter {
  readyState=1;send=vi.fn();ping=vi.fn();
  terminate(){this.emit("close");}
}
describe("PTY continuation gate keeps observable evidence",() => {
  it("sends application heartbeats only to observers while retaining native ping", () => {
    vi.useFakeTimers();
    const handle = attachWsServer({} as HttpServer);
    const server = transport.server!;
    const observer = new Client();
    const session = new Client();
    try {
      server.clients.add(observer);
      server.clients.add(session);
      server.emit("connection", observer, { url: "/ws" });
      server.emit("connection", session, { url: "/ws?session=s" });
      observer.send.mockClear();
      session.send.mockClear();
      vi.advanceTimersByTime(25_000);
      expect(observer.ping).toHaveBeenCalledOnce();
      expect(session.ping).toHaveBeenCalledOnce();
      expect(observer.send).toHaveBeenCalledOnce();
      expect(JSON.parse(observer.send.mock.calls[0]![0])).toMatchObject({ v: 1, type: "ping" });
      expect(session.send).not.toHaveBeenCalled();
    } finally {
      handle.close();
      vi.useRealTimers();
    }
  });

  it("routes through attachWsServer without sending a refused command or hiding review dispatch",async ()=>{
    const handle=attachWsServer({} as HttpServer);const server=transport.server!;
    const client=new Client();server.clients.add(client);server.emit("connection",client,{url:"/ws?session=s"});
    // 接続の登録は DB の口を await してから済むので、 hello が届くまで待つ。
    await vi.waitFor(()=>expect(client.send).toHaveBeenCalled());
    client.send.mockClear(); // The enrollment hello is independent of commands.
    const runtime=new TaskflowRuntime({} as TaskflowRuntimeDeps);
    const review=vi.spyOn(runtime as unknown as {handleRevisorNotice:(id:string)=>Promise<void>},"handleRevisorNotice").mockResolvedValue(undefined);
    const processing=runtime.start();const observed:ConcordiaEvent[]=[];
    const unsubscribe=eventBus.subscribe(event=>observed.push(event));let allowed=false;
    const remove=eventBus.registerInjectGate(()=>allowed);
    try {
      const event={type:"session.inject",target_session_id:"s",source:"revisor",text:"merged",ts:1} as const;
      eventBus.emit(event);await eventBus.whenIdle();
      expect(client.send).not.toHaveBeenCalled();expect(observed).toContain(event);expect(review).toHaveBeenCalledWith("s");
      allowed=true;eventBus.emit({...event,text:"updated",ts:2});await eventBus.whenIdle();
      expect(client.send).toHaveBeenCalledOnce();expect(client.send.mock.calls[0]![0]).toContain("updated");
      expect(review).toHaveBeenCalledTimes(2);
    } finally {remove();unsubscribe();processing.stop();handle.close();review.mockRestore();}
  });
  it("suppresses command delivery without hiding Revisor state from observers",async ()=>{
    const observed:ConcordiaEvent[]=[];const unsubscribe=eventBus.subscribe(ev=>observed.push(ev));
    const remove=eventBus.registerInjectGate(()=>false);
    try{const event={type:"session.inject",target_session_id:"s",source:"revisor",text:"merged",ts:1} as const;
      eventBus.emit(event);expect(observed).toContain(event);expect(await eventBus.canDeliverInject(event)).toBe(false);
    }finally{remove();unsubscribe();}
  });
  it("does not classify a newly claimed human confirmation request as automatic work",()=>{
    expect(isAutomaticContinuationSource("taskflow:residual:decompose:human-confirmation")).toBe(false);
  });
});
