"""Python Playwright + Chromium, isolated studio test host built with CONCORDIA_TEST_PROGRAMS_DIR."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
from urllib.request import urlopen
from playwright.sync_api import expect, sync_playwright

HERE = Path(__file__).parent / 'fixtures' / 'sheets'
TEXT = '森の世界で、やさしく。操作の補助をオンにしてほしい'
CASES = {
    'continuous-development': ({'service-id':'demo','project-code':'p1','goal':'check1','condition':'cycle','limit':2},2),
    'order-made-gaming': ({'resource':'sample-a','subject':'opaque-7','base':3,'actor':'guardian','private-ref':TEXT,'outcome':'accept'},1),
    'actio-patrol': ({'target':'personal','interval':15,'minute':30},1),
    'revisor-delegation': ({'repo':'demo','head':'a'*40,'base':'e'*40,'manifest':'b'*64,'budget':900,'size':'heavy','observation':'observed'},1),
    'sample-count': ({'value':5,'threshold':3},0)
}

def exercise(browser, url, dest, width):
    ctx=browser.new_context(viewport={'width':width,'height':850},color_scheme='dark' if width==390 else 'light')
    p=ctx.new_page()
    errors,requests=[],[]
    p.on('pageerror',lambda err:errors.append(str(err)))
    p.on('request',lambda q:requests.append((q.url,q.post_data or '')))
    p.set_default_timeout(16000)
    dialog=p.locator('dialog')
    def read(path):
        with urlopen(url+'/v1/ana/'+path,timeout=10) as res:return json.load(res)
    def click(label,within=p):
        within.get_by_role('button',name=label,exact=True).first.click()
    def shot(name):
        assert p.evaluate('document.documentElement.scrollWidth<=innerWidth'), name
        p.screenshot(path=dest/f'{width}-{name}.png',full_page=True)
    try:
        p.goto(url+'/ana/workflows')
        expect(p.get_by_role('button',name='管制ビュー')).to_have_count(0)
        click('本人の確認')
        dialog.get_by_label('管理トークン').first.fill('test-token')
        click('確認する',dialog)
        expect(p.get_by_text('本人と確かめられています')).to_be_visible()
        click('管制ビュー')
        expect(p.get_by_text('サービスの登録')).to_be_visible()
        p.get_by_label('環境',exact=True).select_option('sandbox')
        for phrase in ('本人の判断待ち','委託済み','実行不可 ・ 滞留','実行中 ・ 35%','未実行 ・ 0%'):
            expect(p.get_by_text(phrase).first).to_be_visible()
        shot('control')
        p.get_by_label('ワーカー',exact=True).select_option('child-b')
        expect(p.get_by_text('Revisor ・ review')).to_have_count(0)
        p.get_by_label('ワーカー',exact=True).select_option('child-a')
        p.get_by_label('仕事',exact=True).select_option('revisor.review')
        click('次の合成イベント')
        expect(p.get_by_text('試験FAIL ・ 65%')).to_be_visible()
        expect(p.get_by_text('理由 ・ schema-mismatch')).to_be_visible()
        shot('failure')
        click('証跡 artifact-3')
        expect(dialog).to_contain_text('schema-mismatch')
        click('閉じる',dialog)
        click('子の設定')
        expect(dialog).to_contain_text('Nexus 接続確認済み')
        dialog.get_by_label('既定の要求モデル child-a').select_option('full')
        click('設定を保存 child-a',dialog)
        expect(dialog).to_contain_text('設定 v2')
        expect(dialog.get_by_label('既定の要求モデル child-a')).to_have_value('full')
        shot('settings')
        click('閉じる',dialog)
        click('ワークフロー一覧')
        click('シートを取込')
        bad=json.loads((HERE/'sample-count.json').read_text())
        bad['definition']['states'][0]['with']['pin']['const']='a'*64
        def upload(source):
            dialog.get_by_label('定義シート').set_input_files(dict(name='draft.json',mimeType='application/json',buffer=source.encode()))
        upload('{"title":"duplicate",'+json.dumps(bad)[1:])
        expect(dialog).to_contain_text('重複キー')
        upload(json.dumps(bad))
        click('親で検査して編集',dialog)
        expect(dialog).to_contain_text('ダイジェストが一致しません')
        click('戻る',dialog)
        for n,(stem,(values,answers)) in enumerate(CASES.items()):
            file=HERE/(stem+'.json')
            sheet=json.loads(file.read_text())
            name=sheet['group']+'/'+sheet['title']
            click('シートを取込')
            dialog.get_by_label('定義シート').set_input_files(file)
            expect(dialog).to_contain_text(name)
            assert not read('runs')['runs']
            click('親で検査して編集',dialog)
            expect(p.get_by_text('今の接続で動かせる')).to_be_visible()
            if width<700:p.locator('.card').nth(1).click()
            if width>700:shot(stem+'-edit')
            click('保存')
            click('保存だけ',dialog)
            card=p.locator('.sheet').filter(has_text=name).first
            expect(card).to_contain_text('動かせる版なし')
            p.reload()
            click('編集',card)
            expect(p.get_by_text('今の接続で動かせる')).to_be_visible()
            if width<700:p.locator('.card').nth(1).click()
            summary=p.get_by_label('要約',exact=True).first
            new=summary.input_value()+'（合成）'
            summary.fill(new)
            with p.expect_download() as download:click('シートを書出')
            exported=json.loads(Path(download.value.path()).read_text())
            assert exported['definition']['states'][0]['summary']==new
            click('保存')
            click('保存して動かせるようにする',dialog)
            expect(card).to_contain_text('動かせる ・ v2')
            print(width,name,'load, check, save, reload, edit, export and pin v2 OK')
        p.reload()
        expect(p.locator('.wrap.narrow .sheet')).to_have_count(len(CASES))
        shot('list')
        for stem,(values,answers) in CASES.items():
            sheet=json.loads((HERE/(stem+'.json')).read_text())
            name=sheet['group']+'/'+sheet['title']
            for attempt in (1,2):
                click('ワークフロー一覧')
                card=p.locator('.sheet').filter(has_text=name).first
                click('始める',card)
                for field,v in values.items():
                    control=dialog.get_by_label(field+' ／ ').first
                    if sheet['definition']['inputs'][field]['type']=='enum':control.select_option(v)
                    else:control.fill(str(v))
                run_name=stem+'-'+str(attempt)
                dialog.get_by_label('この実行の名前').first.fill(run_name)
                if attempt==1:shot(stem+'-inputs')
                click('1件を始める',dialog)
                row=p.locator('.run').filter(has_text=run_name).first
                for turn in range(answers):
                    expect(row.locator('.confirm')).to_be_visible(timeout=25000)
                    if 'private-ref' in values:
                        for word in ('synthetic-large','child-a','local','demo','connected'):
                            expect(row.locator('.confirm')).to_contain_text(word)
                    if turn==0 and attempt==1:shot(stem+'-decision')
                    with p.expect_response(lambda r:'/decisions/' in r.url and r.request.method=='POST') as res:
                        click('許可',row)
                    assert res.value.ok
                    if turn+1<answers:
                        p.wait_for_function("() => !document.querySelector('.confirm') || document.querySelector('.history')?.innerText.includes('2 周')")
                expect(row.locator('.runHeader')).to_contain_text('完了',timeout=25000)
                rid=row.get_attribute('data-run')
                r=read('runs/'+rid)['run']
                assert r['status']=='completed' and r['flowRev']==2,r
                print(width,name,attempt,rid,'completed')
                if attempt==1:shot(stem+'-result')
        assert len(read('runs')['runs'])==len(CASES)*2
        assert not errors,errors
        assert all(u.startswith(url+'/') and TEXT not in body for u,body in requests), 'unexpected request'
    except Exception:
        print(errors, p.locator('body').inner_text()[-640:])
        p.screenshot(path=dest/f'{width}-error.png',full_page=True)
        raise
    finally:ctx.close()

if __name__=='__main__':
    dest=Path(sys.argv[2])
    dest.mkdir()
    expect.set_options(timeout=16000)
    with sync_playwright() as pw:
        b=pw.chromium.launch(executable_path=shutil.which('chromium'))
        for size in [int(w) for w in sys.argv[3:]] or (1360,390):
            with subprocess.Popen([sys.argv[1],'--live'],text=True,stdin=subprocess.PIPE,stdout=subprocess.PIPE) as host:
                try:
                    port=host.stdout.readline().strip()
                    assert port.isdigit()
                    exercise(b,'http://127.0.0.1:'+port,dest,size)
                finally:host.communicate('\n',timeout=20)
                assert host.returncode==0
        b.close()
