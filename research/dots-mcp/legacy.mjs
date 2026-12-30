// Locked SDK, test endpoints only. No process launch.
import {Client} from '@modelcontextprotocol/sdk/client/index.js';
import {Server} from '@modelcontextprotocol/sdk/server/index.js';
import {InMemoryTransport} from '@modelcontextprotocol/sdk/inMemory.js';
import {SubscribeRequestSchema,ResourceUpdatedNotificationSchema,LATEST_PROTOCOL_VERSION} from '@modelcontextprotocol/sdk/types.js';
import assert from 'node:assert/strict';
export async function legacy(){
  assert.equal(LATEST_PROTOCOL_VERSION,'2025-11-25');
  for(const allowed of [false,true]){
    const s=new Server({name:'fixture',version:'1'},{capabilities:allowed?{resources:{subscribe:true}}:{tools:{}}});
    const c=new Client({name:'test',version:'1'});
    const uri='cc-lab://dots/ready';
    let calls=0;
    if(allowed)s.setRequestHandler(SubscribeRequestSchema,req=>{assert.equal(req.params.uri,uri);calls++;return {};});
    const [a,b]=InMemoryTransport.createLinkedPair();
    await s.connect(a);await c.connect(b);
    if(c.getServerCapabilities().resources?.subscribe){
      const got=new Promise(resolve=>c.setNotificationHandler(ResourceUpdatedNotificationSchema,msg=>resolve(msg.params.uri)));
      await c.subscribeResource({uri});
      await s.sendResourceUpdated({uri});
      assert.equal(await got,uri);
    }
    assert.equal(calls,Number(allowed));
    await c.close();await s.close();
  }
}
