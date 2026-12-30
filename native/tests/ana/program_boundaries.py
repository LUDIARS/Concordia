"""Test only with the loopback SyntheticProvider studio host."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import time
from urllib.error import HTTPError
from urllib.request import Request, urlopen
from studio_sheets import CASES, HERE

def exercise(base):
    def api(path, data=None, status=200):
        req=Request(base+'/v1/ana/'+path,None if data is None else json.dumps(data).encode(),
                    headers={'Content-Type':'application/json','Sec-Fetch-Site':'same-origin','X-Concordia-Admin-Token':'test-token'})
        try:
            with urlopen(req, timeout=15) as res:
                assert res.status==status
                return json.load(res)
        except HTTPError as err:
            assert err.code==status,(path,err.code)
            return json.load(err)

    pins={}
    for stem in CASES:
        body=json.loads((HERE/(stem+'.json')).read_text())
        body['project']='p1'
        assert api('workflows/check',body)['startable']
        saved=api('workflows',body)
        uid=saved['workflow']['uid']
        digest=saved['version']['digest']
        api('workflows/'+uid+'/activate',dict(rev=1,digest=digest))
        pins[stem]=(uid,digest)
    assert not api('runs')['runs']
    serial=0
    def run(stem, changes, cards, end, required=(), absent=()):
        nonlocal serial
        serial+=1
        uid,digest=pins[stem]
        inputs=dict(CASES[stem][0],**changes)
        if 'private-ref' in inputs:
            inputs['private-ref']='ref-'+hashlib.sha256(inputs['private-ref'].encode()).hexdigest()
        packet=dict(project='p1',flow=uid,flowDigest=digest,startKey='synthetic-'+str(serial),title='fixture',inputs=inputs)
        api('runs',dict(packet,flowDigest='0'*64),409)
        rid=api('runs',packet)['run']['id']
        assert api('runs',packet)['run']['id']==rid
        pending=list(cards)
        deadline=time.monotonic()+30
        while time.monotonic()<deadline:
            data=api('runs/'+rid)
            r=data['run']
            if r['status']=='waiting_person':
                state,choice=pending.pop(0)
                assert r['state']==state,(state,r['state'])
                d=next(q for q in api('decisions')['decisions'] if q['run']==rid)
                if serial==1:
                    api('runs/'+rid+'/pause',{})
                    assert api('runs/'+rid)['run']['status']=='paused'
                    api('runs/'+rid+'/resume',{})
                api('decisions/'+d['id'],dict(rev=d['rev'],choice=choice))
            elif r['status']!='running': break
            time.sleep(.07)
        visited={step['id'] for step in data['steps'] if step['visits']>0}
        assert r['status']==end and not pending,(serial,r['state'],r['status'],pending)
        assert set(required)<=visited and not set(absent)&visited,(visited,required,absent)
        if end=='completed':
            # The same version and the same input again: a new run, the same steps and the same typed values.
            key=dict(startKey='again-'+str(serial))
            next_id=api('runs/'+rid+'/again',key)['run']['id']
            assert next_id!=rid and api('runs/'+rid+'/again',key)['run']['id']==next_id
            pending=list(cards)
            while time.monotonic()<deadline:
                other=api('runs/'+next_id)
                if other['run']['status']=='waiting_person':
                    d=next(q for q in api('decisions')['decisions'] if q['run']==next_id)
                    api('decisions/'+d['id'],dict(rev=d['rev'],choice=pending.pop(0)[1]))
                elif other['run']['status']!='running': break
                time.sleep(.07)
            assert other['run']['replayOf']==rid and other['run']['status']==end
            assert other['outputs']==data['outputs'],(other['outputs'],data['outputs'])
            assert [s['visits'] for s in other['steps']]==[s['visits'] for s in data['steps']]
        print(serial,stem,end,' '.join(sorted(visited)),data['outputs'])

    p='actio-patrol'
    run(p,{},[('owner','deny')],'cancelled',absent=['assign'])
    run(p,{'target':'valid'},[],'completed',['assign'],['owner'])
    for target in ['unknown','expired','bad-hash','bad-issuer','bad-scope','bad-target','revoked','missing']:
        run(p,{'target':target},[('hold','allow')],'cancelled',['hold'],['owner','assign'])
    for target in ['existing','unready','stalled']:
        run(p,{'target':target},[],'completed',['read'],['owner','assign'])
    run(p,{'minute':29},[],'completed',absent=['read'])
    run(p,{'target':'no-ack'},[('hold','allow')],'cancelled',['assign','hold'])
    g='order-made-gaming'
    run(g,{'outcome':'restore'},[('overlay','allow')],'completed',['restore'],['adopt'])
    run(g,{'private-ref':'許容範囲を超える速度に変更'},[('hold','allow')],'cancelled',['safe'],['overlay'])
    run(g,{'private-ref':'未知の合成入力'},[('uncertain','deny')],'cancelled',['proposal'],['overlay','safe'])
    run(g,{'subject':'another'},[('hold','deny')],'cancelled',absent=['proposal'])
    run(g,{},[('overlay','deny')],'cancelled',absent=['trial'])
    rv='revisor-delegation'
    run(rv,{'observation':'missing'},[('hold','allow')],'cancelled',['remote'],['judge','combine'])
    run(rv,{'size':'light'},[('judge','allow')],'completed',['light'],['remote'])
    run(rv,{'budget':1},[('hold','deny')],'cancelled',absent=['judge'])
    run('continuous-development',{'condition':'goal-met'},[('decide','allow')],'completed',['advance'])
    run('continuous-development',{'condition':'fail-test'},[('hold','deny')],'cancelled',absent=['review'])
    run('sample-count',{'threshold':10},[],'cancelled')
    print(serial,'boundary scenarios OK')

if __name__=='__main__':
    with subprocess.Popen([sys.argv[1],'--live'],text=True,stdin=subprocess.PIPE,stdout=subprocess.PIPE) as p:
        try:
            port=p.stdout.readline().strip()
            assert port.isdigit()
            exercise('http://127.0.0.1:'+port)
        finally:p.communicate('\n',timeout=20)
