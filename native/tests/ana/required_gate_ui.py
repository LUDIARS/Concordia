"""Offline synthetic lifecycle through the actual loopback ANA server and operator board."""
import hashlib
import json
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from urllib.error import HTTPError
from urllib.request import Request, urlopen
from playwright.sync_api import expect, sync_playwright

HERE=Path(__file__).parent/'fixtures'
POLICY=json.loads((HERE/'gates/implementation.json').read_text())
def inventory(before,after):
    # An isolated producer generates opaque identifiers and content hashes, never working tree paths or source.
    def digest(content):
        return None if content is None else hashlib.sha256(content).hexdigest()
    return sorted((dict(id=digest(name.encode()),before=digest(before.get(name)),after=digest(after.get(name)))
                   for name in before.keys()|after.keys() if before.get(name)!=after.get(name)),key=lambda c:c['id'])

def manifest(changes):
    canonical=json.dumps([1,[[x['id'],x['before'],x['after']] for x in changes]],separators=(',',':'))
    return dict(version=1,changes=changes,digest=hashlib.sha256(canonical.encode()).hexdigest())

def event(seq=1,phase='implementation.finished',head='a',base='f',change='2',candidate='bundle'):
    # Test issuer emulates a normalized change inventory. No source text or file path is sent.
    changes=[{'id':'unit','before':'1'*64,'after':change*64}]
    return dict(schema=1,issuer='codex',artifact='implementation',event=phase,repo='sample',candidate=candidate,
                sequence=seq,head=head*40,base=base*40,manifest=manifest(changes))

def exercise(base,dest):
    def api(path,body=None,status=200,token='test-token'):
        headers={'Content-Type':'application/json','Sec-Fetch-Site':'same-origin','X-Concordia-Admin-Token':token}
        req=Request(base+'/v1/ana/'+path,None if body is None else json.dumps(body).encode(),headers=headers)
        try:
            with urlopen(req,timeout=30) as f:
                assert f.status==status,(f.status,status)
                return json.load(f)
        except HTTPError as e:
            assert e.code==status,(e.code,status,e.read()[:160])
    post='test-implementation-events'
    sheet=json.loads((HERE/(POLICY['destination']['sheet']+'.json')).read_text())
    sheet['project']='p1'
    assert api('workflows/check',sheet)['startable']
    wf=api('workflows',sheet)
    uid=wf['workflow']['uid']
    api(post,event(),403,'')
    api(post,event(),409)
    api('workflows/'+uid+'/activate',dict(rev=1,digest=wf['version']['digest']))
    for mutation in [dict(schema=2),dict(issuer='other'),dict(event='review.result'),dict(artifact='task'),
                     dict(repo='other'),dict(sequence=True),dict(manifest={}),dict(head='f'*40),
                     dict(merge=True),dict(testStatus='passed'),dict(flow='another')]:
        api(post,dict(event(),**mutation),422)
    tampered=event()
    tampered['manifest']['changes'][0]['after']='3'*64
    api(post,tampered,422)
    api(post,event(change='1'),422)
    assert not api('runs')['runs']
    first=api(post,event())
    assert first['testStatus']=='passed'
    with ThreadPoolExecutor(max_workers=4) as pool:
        receipts=list(pool.map(lambda _:api(post,event(2,'pr.candidate')),range(8)))
    assert {r['run'] for r in receipts}=={first['run']}
    assert len(api('runs')['runs'])==1
    api(post,event(),409)
    api(post,event(2,head='b'),409)
    print('unauthorized, inactive, 13 invalid, eight racing deliveries, stale and conflicting events OK')
    def wait(row,step):
        until=time.monotonic()+40
        while time.monotonic()<until:
            r=api('runs/'+row['run'])['run']
            if r['status']=='waiting_person':break
            time.sleep(.15)
        assert r['state']==step and r['status']=='waiting_person',(r['state'],r['status'])
        assert not row['formalAcceptance'] and not row['merge']
    wait(first,'judge')
    print('one run for both notifications',first['run'])
    def board(width,label,expectations):
        page=browser.new_page(viewport={'width':width,'height':890},color_scheme='dark' if width<700 else 'light')
        errors=[]
        page.on('pageerror',lambda e:errors.append(str(e)))
        page.set_default_timeout(18000)
        def click(name):page.get_by_role('button',name=name,exact=True).first.click()
        page.goto(base+'/ana/workflows')
        click('本人の確認')
        page.get_by_label('管理トークン').first.fill('test-token')
        click('確認する')
        click('管制ビュー')
        for row,text in expectations:
            card=page.locator('[data-gate="'+row['run']+'"]')
            expect(card).to_contain_text(text)
            expect(card).to_contain_text('正式検収なし ・ マージ不可')
            expect(card).to_contain_text('サービス ・ revisor')
            expect(card).to_contain_text('委託先 ・ child-b')
            expect(card).to_contain_text(row['head'])
        assert page.evaluate('document.documentElement.scrollWidth<=innerWidth')
        page.screenshot(path=dest/(label+'.png'),full_page=True)
        if label=='initial':
            click('証跡を開く integration')
            expect(page.locator('dialog')).to_contain_text('内容 SHA-256')
            click('閉じる')
            click('レビュー工程へ')
            expect(page.locator('[data-run="'+first['run']+'"] .confirm')).to_be_visible()
        else:
            assert not page.locator('[data-gate="'+first['run']+'"]').count()
        assert not errors,errors
        page.close()
    with sync_playwright() as pw:
        browser=pw.chromium.launch(executable_path=shutil.which('chromium'))
        board(1360,'initial',[(first,'試験 PASS')])
        second=api(post,event(3,base='9'))
        third=api(post,event(4,base='9',change='3'))
        failed=api(post,event(5,head='b',base='9',change='3'))
        assert second['testStatus']==third['testStatus']=='unrun'
        assert failed['replaced']==[first['run'],second['run'],third['run']]
        assert [r['changed'] for r in [second,third,failed]]==[['base'],['manifest'],['head']]
        assert len({r['run'] for r in [first,second,third,failed]})==4
        api(post,event(4,base='9',change='3'),409)
        wait(failed,'hold')
        assert failed['testStatus']=='failed'
        board(390,'failure',[(failed,'試験FAIL')])
        # Every producer uses the same event, regardless of its name. No work starts on ordinary non-implementation events.
        expected=[(failed,'fixture-mismatch')]
        for i,(head,status) in enumerate([('c','unrun'),('d','unrun'),('e','running'),('8','unrun')]):
            key=sorted(f.stem for f in (HERE/'sheets').glob('*.json') if f.stem!='sample-count')[i]
            row=api(post,event(head=head,candidate=key))
            assert row['testStatus']==status
            wait(row,'hold')
            expected.append((row,'試験中' if status=='running' else '未実行・証跡不足'))
        board(1360,'incomplete',expected)
        reverted=api(post,event(6))
        assert reverted['run']!=first['run']
        wait(reverted,'judge')
        old={'x':b'one','keep':b'ok','old':b'remove'}
        new={'x':b'two','keep':b'ok','new':b'add'}
        changes=inventory(old,new)
        assert len(changes)==3 and inventory(new,new)==[]
        fresh=dict(event(candidate='inventory'),manifest=manifest(changes))
        api(post,dict(fresh,manifest=manifest([])),422)
        api(post,dict(fresh,manifest=manifest(changes[::-1])),422)
        api(post,dict(fresh,manifest=manifest(changes+changes)),422)
        observed=api(post,fresh)
        assert observed['testStatus']=='unrun'
        wait(observed,'hold')
        assert len(api('runs')['runs'])==10
        api('workflows/'+uid+'/stop',{})
        api(post,event(7),409)
        sheet.update(uid=uid,baseRev=1)
        sheet['definition']['states'][0]['summary']='別の未認可版'
        edited=api('workflows',sheet)
        api('workflows/'+uid+'/activate',dict(rev=2,digest=edited['version']['digest']))
        api(post,event(7),409)
        assert len(api('runs')['runs'])==10
        print('inventory add/update/delete/no-change, duplicate and unordered, stopped and edited versions OK')
        browser.close()
    print('head/base/manifest changes, reversion, failed, unrun, missing evidence, running and unknown stop OK')
    print('10 distinct ledger runs, no formal acceptance, no merge, no service call')

if __name__=='__main__':
    dest=Path(sys.argv[2])
    dest.mkdir()
    with subprocess.Popen([sys.argv[1],'--live'],text=True,stdin=subprocess.PIPE,stdout=subprocess.PIPE) as p:
        try:
            port=p.stdout.readline().strip()
            assert port.isdigit()
            exercise('http://127.0.0.1:'+port,dest)
        finally:p.communicate('\n',timeout=25)
