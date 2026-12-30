"""Local-only, simulated Nexus. Real parent Book/Engine, no external service."""
import hashlib, json, subprocess, sys, time
from urllib.error import HTTPError
from urllib.request import Request, urlopen
from studio_sheets import HERE, CASES

def exercise(base):
    def api(path,data=None,code=200,token='test-token',site='same-origin'):
        req=Request(base+'/v1/ana/'+path,None if data is None else json.dumps(data).encode(),headers={
            'X-Concordia-Admin-Token':token,'Sec-Fetch-Site':site,'Content-Type':'application/json'})
        try:
            with urlopen(req,timeout=10) as res:
                assert res.status==code
                return json.load(res)
        except HTTPError as err:
            assert err.code==code,(path,code,err.code)
    directory='test-program-workers'
    api(directory,code=403,token='')
    api(directory,code=403,site='cross-site')
    data=api(directory)
    assert data['synthetic']
    change={'revision':1,'worker':'child-a','enabled':False,'default':'compact'}
    for invalid in [dict(change,grant=True),dict(change,worker='unknown'),dict(change,default='other'),dict(change,revision=2)]:
        api(directory,invalid,409)
    assert api(directory,change)['revision']==2
    api(directory,change,409)
    assert api(directory)['children']['child-a']['snapshot']==data['children']['child-a']['snapshot']
    stem='order-made-gaming'
    inputs=dict(CASES[stem][0])
    inputs['private-ref']='ref-'+hashlib.sha256(inputs['private-ref'].encode()).hexdigest()
    def run(tag,alt,profile,state):
        sheet=json.loads((HERE/(stem+'.json')).read_text())
        sheet.update(project='p1',title='case-'+tag)
        for step in sheet['definition']['states']:
            bindings=step.get('with',{})
            if 'const' in bindings.get('alternate',{}):
                bindings['alternate']['const']=alt
                bindings['profile']['const']=profile
        assert api('workflows/check',sheet)['startable']
        record=api('workflows',sheet)
        uid=record['workflow']['uid']
        digest=record['version']['digest']
        api('workflows/'+uid+'/activate',dict(rev=1,digest=digest))
        packet=dict(project='p1',flow=uid,flowDigest=digest,startKey='route-'+tag,title=tag,inputs=inputs)
        rid=api('runs',packet)['run']['id']
        assert api('runs',packet)['run']['id']==rid
        for _ in range(100):
            result=api('runs/'+rid)
            if result['run']['status']=='waiting_person':break
            time.sleep(.15)
        assert result['run']['state']==state,result['run']['state']
        decision=next(d for d in api('decisions')['decisions'] if d['run']==rid)
        if state=='overlay':
            visited={s['id'] for s in result['steps'] if s['visits']}
            assert 'via' in visited and 'proposal' not in visited
            terms=str(decision['request'])
            assert 'child-b' in terms and 'delegation' in terms and 'synthetic-small' in terms,terms
        else:
            assert all(s['visits']==0 for s in result['steps'] if s['id'] in ('safe','overlay'))
        api('decisions/'+decision['id'],dict(rev=decision['rev'],choice='deny'))
        print(tag,state,'OK')
    run('off','none','default','disabled')
    run('delegate','child-b','compact','overlay')
    run('profile-denied','child-b','full','mismatch')
    print('operator, immutable snapshot, stale revision, model binding and routing OK')

if __name__=='__main__':
    with subprocess.Popen([sys.argv[1],'--live'],text=True,stdin=subprocess.PIPE,stdout=subprocess.PIPE) as p:
        try:
            port=p.stdout.readline().strip()
            assert port.isdigit()
            exercise('http://127.0.0.1:'+port)
        finally:p.communicate('\n',timeout=20)
