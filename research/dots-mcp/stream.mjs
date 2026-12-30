// A narrow wire fixture for the 2026 request-scoped subscription, never a production MCP endpoint.
import {createServer} from 'node:http';
import {randomUUID} from 'node:crypto';
import {once} from 'node:events';
import assert from 'node:assert/strict';

const V='2026-07-28', ns='io.modelcontextprotocol/', sub=ns+'subscriptionId';
const uri='cc-lab://dots/ready', notifications={resourceSubscriptions:[uri]};
const validFilter=x=>JSON.stringify(x)===JSON.stringify(notifications);
export async function streamLab(getHints){
  const credential='Bearer '+randomUUID(), streams=new Map();
  let active=true, origin, reads=0;
  const server=createServer(async(req,res)=>{
    const h=req.headers;
    const reject=(n,code,id=null,data)=>res.writeHead(n,{'content-type':'application/json'})
      .end(JSON.stringify({jsonrpc:'2.0',id,error:{code,message:'fixture rejected',data}}));
    if(req.url!='/mcp'||req.method!=='POST')return reject(405,-32600);
    if(h.host!==origin.slice(7)||(h.origin && h.origin!==origin))return reject(403,-32600);
    if(!active||h.authorization!==credential)return reject(401,-32600);
    if(!h['content-length']||Number(h['content-length'])>4096)return reject(413,-32600);
    let buf='',request;
    try{for await(const chunk of req)buf+=chunk;request=JSON.parse(buf);}catch{return reject(400,-32700);}
    const {id,method,params}=request??{}, meta=params?._meta;
    if(!id||request.jsonrpc!=='2.0'||!meta?.[ns+'clientCapabilities']||!meta[ns+'protocolVersion'])
      return reject(400,-32602,id);
    if(h['mcp-method']!==method||meta[ns+'protocolVersion']!==h['mcp-protocol-version']||
       (method==='resources/read'&&h['mcp-name']!==params.uri))return reject(400,-32020,id);
    if(meta[ns+'protocolVersion']!==V)return reject(400,-32022,id,{supported:[V],requested:meta[ns+'protocolVersion']});
    const ok=result=>res.writeHead(200,{'content-type':'application/json','cache-control':'no-store'})
      .end(JSON.stringify({jsonrpc:'2.0',id,result:{resultType:'complete',...result}}));
    if(method==='server/discover')return ok({supportedVersions:[V],capabilities:{resources:{subscribe:true}},
      _meta:{[ns+'serverInfo']:{name:'dots-lab',version:'0.1'}}});
    if(method==='resources/read'){
      if(params.uri!==uri)return reject(404,-32002,id);
      reads++;
      return ok({contents:[{uri,mimeType:'application/json',text:JSON.stringify(getHints())}]});
    }
    if(method!=='subscriptions/listen')return reject(404,-32601,id);
    if(!validFilter(params.notifications))return reject(400,-32602,id);
    res.writeHead(200,{'Content-Type':'text/event-stream','Cache-Control':'no-store','X-Accel-Buffering':'no'});
    const send=(method,extra)=>res.write('event: message\ndata: '+JSON.stringify({jsonrpc:'2.0',method,
      params:{_meta:{[sub]:id},...extra}})+'\n\n');
    send('notifications/subscriptions/acknowledged',{notifications});
    streams.set(res,()=>send('notifications/resources/updated',{uri}));
    res.on('close',()=>streams.delete(res));
  });
  server.listen(0,'127.0.0.1');
  await once(server,'listening');
  origin='http://127.0.0.1:'+server.address().port;
  function post(method,params={},overrides={},version=V){
    const id=randomUUID();
    const body=JSON.stringify({jsonrpc:'2.0',id,method,params:{...params,_meta:{
      [ns+'protocolVersion']:version,[ns+'clientInfo']:{name:'lab-consumer',version:'0.1'},[ns+'clientCapabilities']:{}}}});
    const headers={'MCP-Protocol-Version':version,'Mcp-Method':method,accept:'application/json, text/event-stream',
      authorization:credential,origin,'content-type':'application/json',...(params.uri?{'Mcp-Name':params.uri}:{}),...overrides};
    return {id,response:fetch(origin+'/mcp',{method:'POST',body,headers,redirect:'error'})};
  }
  async function rpc(method,params) {
    const {id,response}=post(method,params);
    const res=await response;
    assert.equal(res.status,200);
    const msg=await res.json();
    assert.equal(msg.id,id);
    assert.equal(msg.result.resultType,'complete');
    return msg.result;
  }
  return {
    post,get reads(){return reads;},
    revoke(){active=false;for(const r of streams.keys())r.destroy();streams.clear();},
    notify(){if(active)for(const [r,send] of streams)if(!send())r.destroy();},
    async read(){
      const result=await rpc('resources/read',{uri});
      assert.equal(result.contents[0].uri,uri);
      const hints=JSON.parse(result.contents[0].text);
      assert(hints.length<=128 && hints.every(x=>Object.keys(x).sort().join()==='id,seq'&&
        typeof x.id==='string'&&Number.isSafeInteger(x.seq)&&x.seq>0));
      return hints;
    },
    async listen(){
      const disc=await rpc('server/discover');
      assert(disc.supportedVersions.includes(V)&&disc.capabilities.resources.subscribe===true);
      const {id,response}=post('subscriptions/listen',{notifications});
      const res=await response;
      assert.equal(res.headers.get('content-type'),'text/event-stream');
      const reader=res.body.pipeThrough(new TextDecoderStream()).getReader();
      let buf='';
      async function receive(method){
        while(!buf.includes('\n\n')){
          const frame=await reader.read();
          if(frame.done)throw Error('disconnected');
          buf+=frame.value;
          assert(buf.length<=65536);
        }
        const i=buf.indexOf('\n\n'), data=buf.slice(0,i).split('\n').find(x=>x.startsWith('data: '));
        buf=buf.slice(i+2);
        const msg=JSON.parse(data.slice(6));
        assert.equal(msg.method,method);
        assert.equal(msg.params._meta[sub],id);
        return msg.params;
      }
      const ack=await receive('notifications/subscriptions/acknowledged');
      assert(validFilter(ack.notifications));
      return {async next(){
        const p=await receive('notifications/resources/updated');
        assert.deepEqual(p,{_meta:{[sub]:id},uri});
      },close:()=>reader.cancel()};
    },
    close(){server.close();server.closeAllConnections();}
  };
}
