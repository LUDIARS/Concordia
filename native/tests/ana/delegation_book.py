"""Test ONLY the isolated C++ studio host. No configurable HTTP destination."""
import json
import shutil
import subprocess
import sys
import time
from pathlib import Path
from urllib.error import HTTPError
from urllib.request import Request, ProxyHandler, build_opener

from delegation_patterns import ROOT, catalog


def exercise(base, shots=None):
    client = build_opener(ProxyHandler({}))

    def api(path, data=None, status=200, owner=True):
        req = Request(base+'/v1/ana/'+path, None if data is None else json.dumps(data).encode(),
                      headers={'X-Concordia-Admin-Token':'test-token' if owner else '',
                               'Sec-Fetch-Site':'same-origin','Content-Type':'application/json'})
        try:
            with client.open(req,timeout=15) as res:
                assert res.status == status
                return json.load(res)
        except HTTPError as err:
            assert err.code == status, (path, status, err.code, err.read().decode())

    def wait(rid, states):
        for _ in range(140):
            value = api('runs/'+rid)
            if value['run']['status'] in states:
                return value
            time.sleep(.1)
        raise AssertionError(value)

    def browser():
        from playwright.sync_api import sync_playwright
        shots.mkdir(exist_ok=True, parents=True)
        with sync_playwright() as pw:
            chromium = pw.chromium.launch(executable_path=shutil.which('chromium'))
            try:
                for width, name in [(1280,'codex-cloud'),(390,'grok-cloud')]:
                    p = chromium.new_page(viewport=dict(width=width,height=900))
                    p.set_default_timeout(15000)
                    errors = []
                    p.on('pageerror',lambda e: errors.append(str(e)))
                    p.route('**/*',lambda r:r.continue_() if r.request.url.startswith(base+'/') else r.abort())
                    p.goto(base+'/ana/workflows')
                    dialog = p.locator('dialog')
                    def click(label, el=p):
                        el.get_by_role('button',name=label,exact=True).first.click()
                    click('本人の確認')
                    dialog.get_by_label('管理トークン').first.fill('test-token')
                    click('確認する',dialog)
                    p.get_by_text('本人と確かめられています').wait_for()
                    for key in saved:
                        p.get_by_text('delegation/'+key,exact=True).first.wait_for()
                    assert p.evaluate('document.documentElement.scrollWidth<=innerWidth')
                    p.screenshot(path=shots/f'{width}-list.png',full_page=True)
                    click('シートを取込')
                    dialog.get_by_label('定義シート').set_input_files(str(ROOT/'sheets'/(name+'.json')))
                    click('親で検査して編集',dialog)
                    p.get_by_text('今の接続で動かせる').first.wait_for()
                    assert p.evaluate('document.documentElement.scrollWidth<=innerWidth')
                    p.get_by_text('【未接続】',exact=False).first.wait_for()
                    assert not errors, errors
                    p.screenshot(path=shots/f'{width}-import.png',full_page=True)
                    p.close()
                    print('Browser',width,name,'OK')
            finally:
                chromium.close()

    saved = {}
    for row, sheet in catalog():
        body = dict(sheet,project='p1')
        api('workflows',body,403,owner=False)
        check = api('workflows/check',body)
        assert check['startable'], check
        rec = api('workflows',body)
        assert not rec['workflow']['active']
        saved[row['id']] = (rec['workflow']['uid'],rec['version']['digest'])
    assert len(api('workflows')['workflows']) == 9
    if shots:
        browser()
    assert not api('runs')['runs']
    for key,(uid,pin) in saved.items():
        api('workflows/'+uid+'/activate',dict(rev=1,digest=pin))
        for choice, expected in [('deny','cancelled'),('allow','failed')]:
            packet = dict(project='p1',flow=uid,flowDigest=pin,startKey=key+'-'+choice,title=key,
                          inputs={'ticket':'fixture-request'})
            api('runs',dict(packet,flowDigest='0'*64),409)
            rid = api('runs',packet)['run']['id']
            assert api('runs',packet)['run']['id'] == rid
            assert wait(rid,['waiting_person'])['run']['state'] == 'review'
            card, = [d for d in api('decisions')['decisions'] if d['run']==rid]
            api('decisions/'+card['id'],dict(rev=card['rev'],choice=choice))
            end = wait(rid,['failed','blocked','cancelled','completed'])
            assert end['run']['status'] == expected, end
            step = next(x for x in end['steps'] if x['id']=='dispatch')
            assert step['visits'] == int(choice=='allow'), step
            if choice == 'allow':
                kick, = end['kicks']
                assert kick['subject'] == 'session-run.start' and kick['attempt'] == 1
                assert kick['error'] == 'not-allowed' and kick['effect'] == 'none'
            else:
                assert not end['kicks']
        print(key, 'replay, deny and unregistered target OK')
    assert len(api('runs')['runs']) == 18


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('run without -O')
    with subprocess.Popen([sys.argv[1],'--live'],text=True,stdin=subprocess.PIPE,stdout=subprocess.PIPE) as host:
        try:
            port = host.stdout.readline().strip()
            assert port.isdigit()
            exercise('http://127.0.0.1:'+port,Path(sys.argv[2]) if len(sys.argv)>2 else None)
        finally:
            host.communicate('\n', timeout=20)
