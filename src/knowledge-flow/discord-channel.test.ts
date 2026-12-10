import { makeRawTestDbPort } from "../../tests/helpers/db.js";
import type { Client, Message } from "discord.js";
import { expect, it, vi } from "vitest";
import { discordArticleFlow } from "../discord/knowledge-flow.js";
import { knowledgeChannelsRouter } from "../api/knowledge-channels.js";
import { watchedChannels } from "./watched-channels.js";
import { seedJobs, notifyArticle } from "./article-ledger.js";
import { startThreadDelivery } from "./thread-delivery.js";

const guild="123456789012345678", channel="223456789012345678", post="323456789012345678";
const url="https://discord.com/channels/"+guild+"/"+channel;
function message(text:string) {
  return {id:post,guildId:guild,channelId:channel,channel:{isThread:()=>false},content:text,author:{id:"human",bot:false}} as unknown as Message;
}
it("uses the shared article job after WebUI registration, ignores repeated edits, and stops after removal",async()=>{
  const {db,port}=makeRawTestDbPort();
  {
    const flow=await discordArticleFlow(port,{} as Client,guild);
    const api=knowledgeChannelsRouter(watchedChannels(port),()=>true);
    const change=(enabled:boolean)=>api.request("/",{method:"POST",headers:{"content-type":"application/json"},body:JSON.stringify({target:url,enabled})});
    const auto=(body:unknown)=>api.request("/auto-receive",{method:"PUT",headers:{"content-type":"application/json"},body:JSON.stringify(body)});
    await flow.receive(message("https://example.org/ignored"));
    expect((await change(true)).status).toBe(200);
    // 自動受付は既定オフ。 切り替えは同じ flow に再起動なしで効く (KF-10)。
    await flow.receive(message("https://example.org/off"));
    expect((await auto({})).status).toBe(400);
    expect(await (await api.request("/")).json()).toMatchObject({autoReceive:false});
    expect(await (await auto({enabled:true})).json()).toMatchObject({autoReceive:true,channels:[{channel}]});
    await flow.receive(message("https://example.org/a"));
    const edited=Object.assign(message("https://example.org/a https://example.org/b"),{editedTimestamp:123});
    await flow.receive(edited,message(""));
    await flow.receive(edited,message(""));
    expect((await change(false)).status).toBe(200);
    await flow.receive(message("https://example.org/removed"));
    await seedJobs(port);
    expect(db.prepare("SELECT COUNT(*) AS n FROM knowledge_flow_jobs").get()).toEqual({n:2});
    expect(db.prepare("SELECT COUNT(*) AS n FROM knowledge_flow_receipts").get()).toEqual({n:2});
    await notifyArticle(port,1,"analysis");
    expect(db.prepare("SELECT channel,thread FROM knowledge_flow_notifications").get()).toEqual({channel:"discord:"+guild+":"+channel,thread:"post:"+channel+":"+post});
  }
});
it("refuses a settings change from anyone but the local operator",async()=>{
  const {port}=makeRawTestDbPort();
  {
    const watches=watchedChannels(port);
    await watches.ready;
    const response=await knowledgeChannelsRouter(watches,()=>false).request("/auto-receive",{method:"PUT",headers:{"content-type":"application/json"},body:JSON.stringify({enabled:true})});
    expect(response.status).toBe(403);
    expect(watches.autoReceive()).toBe(false);
  }
});
it("accepts the management command only from a guild manager and routes results through the matching guild",async()=>{
  const {port}=makeRawTestDbPort();
  const send=vi.fn(async()=>{}), other=vi.fn(async()=>{}), slack=vi.fn(async()=>{});
  const thread={send,isThread:()=>true,parentId:channel};
  const client={channels:{fetch:async()=>({guildId:guild,isTextBased:()=>true,messages:{fetch:async()=>({thread})}})}} as unknown as Client;
  const flow=await discordArticleFlow(port,client,guild);
  vi.useFakeTimers();
  const stopDiscord=flow.startDelivery(()=>{});
  const stopOther=startThreadDelivery(port,other,()=>{},"999999999999999999");
  const stopSlack=startThreadDelivery(port,slack,()=>{});
  try{
    await watchedChannels(port).setAutoReceive(true);
    const permission=vi.fn<()=>boolean>().mockReturnValue(false);
    const command=Object.assign(message("ナレッジ監視 登録"),{member:{permissions:{has:permission}},reply:vi.fn(async()=>{})});
    await flow.command(command);
    expect(await watchedChannels(port).list()).toHaveLength(0);
    permission.mockReturnValue(true);
    await flow.command(command);
    await flow.receive(message("https://example.org"));
    await notifyArticle(port,1,"review");
    await vi.advanceTimersByTimeAsync(2500);
    expect(send).toHaveBeenCalledWith({content:"記事 #1 を受け付けました。ナレッジとして取り込みます。",allowedMentions:{parse:[]}});
    await vi.advanceTimersByTimeAsync(2000);
    expect(send).toHaveBeenCalledWith({content:"review",allowedMentions:{parse:[]}});
    expect(slack).not.toHaveBeenCalled();expect(other).not.toHaveBeenCalled();
  }finally{await Promise.all([stopDiscord(),stopOther(),stopSlack()]);vi.useRealTimers();}
});
