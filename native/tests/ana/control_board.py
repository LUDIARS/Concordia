"""Exercise the read-only parent view and its link to an existing operator decision."""
from studio_sheets import HERE,CASES
from playwright.sync_api import expect, sync_playwright
from urllib.request import Request,urlopen
import json,shutil,subprocess,sys,time
from pathlib import Path

def exercise(base,dest):
    def api(path,data=None):
        req=Request(base+'/v1/ana/'+path,None if data is None else json.dumps(data).encode(),
                    headers={'Content-Type':'application/json','Sec-Fetch-Site':'same-origin','X-Concordia-Admin-Token':'test-token'})
        with urlopen(req,timeout=15) as r:return json.load(r)
    stem='actio-patrol'
    sheet=json.loads((HERE/(stem+'.json')).read_text())
    sheet.update(project='p1')
    record=api('workflows',sheet)
    uid=record['workflow']['uid']
    digest=record['version']['digest']
    api('workflows/'+uid+'/activate',dict(rev=1,digest=digest))
    packet=dict(project='p1',flow=uid,flowDigest=digest,startKey='board-one',title='巡回の検収',inputs=CASES[stem][0])
    rid=api('runs',packet)['run']['id']
    with sync_playwright() as pw:
        b=pw.chromium.launch(executable_path=shutil.which('chromium'))
        p=b.new_page(viewport={'width':1160,'height':900})
        def click(name):p.get_by_role('button',name=name,exact=True).first.click()
        p.set_default_timeout(25000)
        p.goto(base+'/ana/workflows')
        click('本人の確認')
        p.get_by_label('管理トークン').first.fill('test-token')
        click('確認する')
        click('管制ビュー')
        expect(p.get_by_text('人間の判断待ち ・ 1')).to_be_visible(timeout=18000)
        p.screenshot(path=dest/'parent-decision.png',full_page=True)
        click('判断カードへ')
        row=p.locator('[data-run="'+rid+'"]')
        expect(row.locator('.confirm')).to_contain_text('sandbox.execute',timeout=18000)
        assert api('runs/'+rid)['run']['status']=='waiting_person'
        row.get_by_role('button',name='拒否',exact=True).click()
        for _ in range(100):
            if api('runs/'+rid)['run']['status']=='cancelled':break
            time.sleep(.1)
        click('管制ビュー')
        expect(p.get_by_text('人間の判断待ち ・ 0')).to_be_visible(timeout=15000)
        assert api('runs/'+rid)['run']['status']=='cancelled' and len(api('runs')['runs'])==1
        print('parent operator view, pinned run, decision detail, denial and refresh OK')
        b.close()

if __name__=='__main__':
    with subprocess.Popen([sys.argv[1],'--live'],text=True,stdin=subprocess.PIPE,stdout=subprocess.PIPE) as p:
        try:
            port=p.stdout.readline().strip()
            assert port.isdigit()
            exercise('http://127.0.0.1:'+port,Path(sys.argv[2]))
        finally:p.communicate('\n',timeout=20)
