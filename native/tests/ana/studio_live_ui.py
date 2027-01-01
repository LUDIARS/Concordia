"""Author, save, start and answer a workflow against the real engine and a synthetic provider.

Run with Python Playwright, Chromium and the path to concordia_ana_studio_test_host. An optional second path receives screenshots.
"""
import json
import shutil
import subprocess
import sys
from pathlib import Path

from playwright.sync_api import sync_playwright

JOB = "撮影"
ARTICLE = Path(__file__).parents[2] / "examples" / "workflows" / "officina-article.json"
COMMIT = "0123456789abcdef0123456789abcdef01234567"


def answer_words(page, row):
    """What the ledger says of the kept text decides between a link to the jobs page and a sentence."""
    said = {}
    def add_kept(route):
        reply = route.fetch()
        body = reply.json()
        for kick in body.get("kicks", []):
            kick["kept"] = said
        for decision in body.get("decisions", []):
            for asked in decision.get("request", []):
                if "answerOf" in asked:
                    asked["kept"] = said
        route.fulfill(response=reply, json=body)
    page.route("**/v1/ana/**", add_kept)
    links = row.get_by_role("link", name="答えを読む")
    said.update(state="kept", bytes=90000, cut=True)
    links.nth(2).wait_for(timeout=15000)
    assert links.count() == 3 and row.get_by_text("先頭だけ残っています。", exact=False).count() == 3
    assert links.first.get_attribute("href").startswith("/session-runs?request=srq_")
    for state, words in (("expired", "期限が過ぎて消えています"), ("problem", "取れませんでした")):
        said["state"] = state
        row.get_by_text(words, exact=False).nth(2).wait_for(timeout=15000)
        assert links.count() == 0
    page.unroute("**/v1/ana/**")


def article(page, name, click, fits, shot):
    """The sheet we hand out: an outside agent does two steps, and a person reads what came back."""
    dialog = page.locator("dialog")
    sheet = json.loads(ARTICLE.read_text())
    sheet["group"] = name  # one server serves every screen size
    click("ワークフロー一覧")
    click("シートを取込")
    dialog.get_by_label("定義シート").set_input_files({"name": "officina-article.json", "mimeType": "application/json", "buffer": json.dumps(sheet).encode()})
    click("親で検査して編集", dialog)
    page.get_by_text("今の接続で動かせる").wait_for()
    page.locator(".card").nth(1).click()
    assert page.get_by_label("頼みの文").input_value().startswith("Officina更新の記事の材料を集める")
    fits()
    shot("article-step")
    click("保存")
    click("保存して動かせるようにする")
    card = page.locator(".entry", has_text=name + "/" + sheet["title"])
    card.get_by_text("動かせる ・ v1").wait_for()
    who = card.locator(".outline li")
    assert who.count() == 5, who.count()
    assert who.nth(0).inner_text().endswith("dots") and "reviewer が決める" in who.nth(2).inner_text()
    card.get_by_text("まだ動かしていません。").wait_for()
    click("始める", card)
    dialog.get_by_label("since ／ 名前・番号").first.fill("a" * 40)
    dialog.get_by_label("この実行の名前").first.fill(name + " article")
    click("1件を始める")
    row = page.locator(".run", has_text=name + " article")
    ask = row.locator(".confirm", has_text="この記事を載せてよい")
    ask.wait_for(timeout=30000)
    fits()
    shot("article-read")
    click("返事を読む", ask)
    dialog.get_by_text("正しさは確かめていません", exact=False).wait_for()
    dialog.get_by_text("<b>太字にはならない</b>", exact=False).wait_for()  # shown as words, never rendered
    assert dialog.locator(".words b, .words a").count() == 0
    fits()
    shot("article-reply")
    click("閉じる", dialog)
    click("ワークフロー一覧")
    card.get_by_text("答え待ち 1 件").wait_for()
    fits()
    shot("article-list")
    click("実行を見る", card)
    click("許可", row)
    row.locator(".confirm", has_text="AIノートに置いて公開した").wait_for(timeout=15000)
    click("許可", row)
    row.locator(".runHeader", has_text="完了").wait_for(timeout=15000)
    print("an outside agent wrote, a person read and decided")


def exercise(page, url, name, shots):
    failures = []
    page.on("pageerror", lambda err: failures.append(str(err)))
    page.set_default_timeout(6000)
    page.goto(url)
    dialog = page.locator("dialog")
    phone = page.viewport_size["width"] <= 780

    def click(label, within=page):
        within.get_by_role("button", name=label, exact=True).first.click()

    def fits():
        assert page.evaluate("document.documentElement.scrollWidth <= innerWidth"), "overflow"
        if phone:  # big enough for a finger; a checkbox is pressed through its label
            small = page.evaluate("""() => [...document.querySelectorAll('button,select,summary,input:not([type=checkbox])')].map(e => [e, e.getBoundingClientRect()])
                .filter(([, r]) => r.width > 0 && (r.height < 43.5 || r.width < 43.5)).map(([e, r]) => (e.ariaLabel || e.textContent).slice(0, 20) + ' ' + Math.round(r.width) + 'x' + Math.round(r.height))""")
            assert not small, small

    def shot(label):
        if shots:
            page.screenshot(path=f"{shots}/{name}-{label}.png", full_page=True)

    def step(n):
        page.locator(".card").nth(n).click()

    def choose(label, option):
        page.get_by_label(label, exact=True).select_option(label=option)

    # Reading needs no identity, changing does.
    click("本人の確認")
    dialog.get_by_label("管理トークン").first.fill("wrong")
    click("確認する")
    dialog.get_by_text("このトークンでは").wait_for()
    dialog.get_by_label("管理トークン").first.fill("test-token")
    click("確認する")
    page.get_by_text("本人と確かめられています").wait_for()

    click("新規作成")
    click("作る", dialog)
    page.get_by_text("今の接続で動かせる").wait_for()
    step(0)
    page.get_by_label("値の名前 1").fill("build")
    click("値を足す")
    page.get_by_label("値の名前 2").fill("commit")
    choose("値の種類 2", "コミット")
    click("はじめの後に追加")
    dialog.get_by_text("対象版の記録を読む").click()
    page.get_by_text("件の直す所").wait_for()
    fits()
    shot("unbound")
    choose("build ／ 名前・番号", "はじめの値 ・ build")
    choose("commit ／ コミット", "はじめの値 ・ commit")
    choose("variant ／ 名前・番号", "決まった値を入れる")
    page.get_by_label("決まった値 variant").fill("win")
    choose("pendingのとき", "間を空けて読み直す")
    assert page.get_by_label("読み直す間（秒）").input_value() == "60"
    step(2)
    choose("拒否のとき", "戻る：02 対象版の記録を読む")
    shot("loop")
    assert page.get_by_label("このステップに入れる回数の上限").input_value() == "3"
    page.get_by_text("今の接続で動かせる").wait_for()
    assert "拒否 → 02 に戻る" in page.locator(".column").inner_text()
    page.locator("[data-step=end]").click()
    click("値を足す")
    page.get_by_label("返す値の名前 1").fill("record")
    choose("返す値の元 1", "対象版の記録を読む ・ seq")
    page.wait_for_timeout(700)
    page.get_by_text("今の接続で動かせる").wait_for()
    fits()
    shot("outputs")
    fits()
    shot("editor")
    click("名前を変更")
    dialog.get_by_label("グループ名").first.fill("release")
    dialog.get_by_label("ワークフロー名").first.fill(name)
    click("変更", dialog)
    page.wait_for_timeout(600)
    click("保存")
    shot("save")
    click("保存して動かせるようにする")
    card = page.locator(".sheet", has_text="release/" + name)
    card.get_by_text("動かせる ・ v1").wait_for()
    print("authored, bound, checked, saved and activated")

    click("始める", card)
    dialog.get_by_label("build ／ 名前・番号").first.fill("b7")
    dialog.get_by_label("commit ／ コミット").first.fill("abc")
    click("1件を始める")
    dialog.locator(".issue", has_text="commit").wait_for()
    dialog.get_by_label("commit ／ コミット").first.fill(COMMIT)
    dialog.get_by_label("この実行の名前").first.fill(name + " b7")
    fits()
    shot("start")
    click("1件を始める")
    row = page.locator(".run", has_text=name + " b7")
    for answer in ["拒否", "許可"]:
        row.get_by_role("button", name=answer, exact=True).wait_for(timeout=15000)
        fits()
        shot("run-" + ("deny" if answer == "拒否" else "allow"))
        click(answer, row)
        page.wait_for_timeout(300)
    row.get_by_text("完了", exact=False).first.wait_for(timeout=15000)
    row.get_by_text("2 周").first.wait_for()
    row.get_by_text("返した値").wait_for()
    shot("done")
    click("同じ入力でもう一度", row)
    click("もう一度始める", dialog)
    page.get_by_text("同じ版と同じ入力でもう一度動かしたもの", exact=False).wait_for()
    fits()
    shot("again")
    again = page.locator(".run", has_text=name + " b7").first
    again.get_by_role("button", name="取り消す", exact=True).wait_for()
    click("取り消す", again)
    print("started once, sent back, read again and completed by the engine")

    # Nothing lives in the browser: a reload shows the same.
    page.reload()
    row.first.wait_for()  # the address keeps the list and the run that were open
    click("ワークフロー一覧")
    card = page.locator(".sheet", has_text="release/" + name)
    card.get_by_text("動かせる ・ v1").wait_for()
    click("編集", card)
    step(2)
    page.get_by_label("要約").fill("もう一人が確かめる")
    page.wait_for_timeout(700)
    page.locator("h1").click()
    page.get_by_text("今の接続で動かせる").wait_for()
    click("保存")
    click("保存だけ")
    card.get_by_text("最新 v2", exact=False).wait_for()
    card.get_by_text("動かせる ・ v1").wait_for()
    click("版", card)
    dialog.get_by_text("動かせる版", exact=True).wait_for()
    assert dialog.locator(".sheet").count() == 2
    fits()
    shot("versions")
    click("この版を動かせるようにする")
    card.get_by_text("動かせる ・ v2").wait_for()
    click("止める", card)
    click("止める", dialog)
    card.get_by_text("動かせる版なし").wait_for()
    assert card.get_by_role("button", name="始める").is_disabled()
    shot("list")
    print("versions kept, chosen and stopped")

    # A registered job runs once through the real session-run ledger; only its launcher and runner are fake.
    click("新規作成")
    click("作る", dialog)
    page.get_by_text("今の接続で動かせる").wait_for()
    click("はじめの後に追加")
    fits()
    shot("jobs")
    dialog.get_by_text(JOB).first.click()
    page.get_by_text("今の接続で動かせる").wait_for()
    assert page.get_by_text("頼む前の人の確認").count() == 0  # its registration is the permission here
    page.get_by_role("button", name="頼む前に人が確かめる").wait_for()
    fits()
    shot("job-step")
    # A sheet that names a job nobody registered says so instead of looking ready.
    page.get_by_text("渡す値").first.click()
    target = page.get_by_label("決まった値 target").input_value()
    page.get_by_label("決まった値 target").fill("unbound")
    page.wait_for_timeout(700)
    page.locator("h1").click()
    page.get_by_text("登録に無い仕事がある").wait_for()
    assert page.get_by_text("今の接続で動かせる").count() == 0
    page.get_by_text("登録に無い仕事。いまは始めても起動しない").first.wait_for()
    page.get_by_label("profile ／ 名前・番号").wait_for()  # a job has no model
    fits()
    shot("job-unregistered")
    page.get_by_label("決まった値 target").fill(target)
    page.wait_for_timeout(700)
    page.locator("h1").click()
    page.get_by_text("今の接続で動かせる").wait_for()
    step(0)
    page.get_by_text("周期", exact=True).click()
    page.get_by_text("決まった間隔でも始める").click()
    page.get_by_label("間隔（分）").wait_for()
    page.get_by_text("件の直す所").wait_for()
    page.get_by_label("毎回入れる target").fill("t0")
    page.wait_for_timeout(700)
    page.get_by_text("今の接続で動かせる").wait_for()
    fits()
    shot("every")
    click("名前を変更")
    dialog.get_by_label("ワークフロー名").first.fill("job-" + name)
    click("変更", dialog)
    page.wait_for_timeout(600)
    click("保存")
    click("保存して動かせるようにする")
    card = page.locator(".sheet", has_text="job-" + name)
    card.get_by_text("動かせる ・ v1").wait_for()
    card.get_by_text("に始まる", exact=False).wait_for()
    click("始める", card)
    dialog.get_by_label("target ／ 名前・番号").first.fill("t1")
    dialog.get_by_label("この実行の名前").first.fill(name + " job")
    click("1件を始める")
    row = page.locator(".run", has_text=name + " job")
    row.locator(".confirm", has_text="この内容で進めてよい").wait_for(timeout=20000)
    shot("job-run")
    click("許可", row)
    row.locator(".runHeader", has_text="完了").wait_for(timeout=15000)
    print("a registered job ran through the ledger")

    # A step asks in words, and the next one gets the place of the answer.
    click("ワークフロー一覧")
    click("新規作成")
    click("作る", dialog)
    for nth in range(2):
        page.get_by_role("button", name="の後に追加", exact=False).nth(nth).click()
        dialog.get_by_text("文で頼む").first.click()
        page.get_by_text("頼みの文がまだ無い", exact=False).first.wait_for()
        assert page.get_by_label("対象 ／", exact=False).count() == 0  # this job takes no item
        page.get_by_label("頼みの文").fill(["この変更を読む", "前の答えを見直す"][nth])
        page.wait_for_timeout(700)
        page.locator("h1").click()
    page.get_by_label("前の答え ／ コミット（省ける）").select_option("ref:answer")
    page.get_by_text("今の接続で動かせる").wait_for()
    page.get_by_label("失敗のわけで分ける").select_option("launch-refused")
    page.get_by_label("失敗のうち「起動を断られた」のとき").select_option(label="中止で終える")
    page.wait_for_timeout(700)
    page.get_by_text("今の接続で動かせる").wait_for()
    fits()
    shot("ask-words")
    click("名前を変更")
    dialog.get_by_label("ワークフロー名").first.fill("ask-" + name)
    click("変更", dialog)
    page.wait_for_timeout(600)
    click("保存")
    click("保存して動かせるようにする")
    card = page.locator(".sheet", has_text="ask-" + name)
    card.get_by_text("動かせる ・ v1").wait_for()
    click("始める", card)
    dialog.get_by_label("target ／ 名前・番号").first.fill("t1")
    dialog.get_by_label("この実行の名前").first.fill(name + " ask")
    click("1件を始める")
    row = page.locator(".run", has_text=name + " ask")
    row.locator(".confirm", has_text="この内容で進めてよい").wait_for(timeout=30000)
    place = "答えの場所: K/results claude/run-1-files"
    assert row.get_by_text(place, exact=False).count() == 3
    # The person who decides sees the place of the last answer in the card itself.
    assert row.locator(".confirm").get_by_text(place, exact=False).count() == 1
    answer_words(page, row)
    fits()
    shot("ask-run")
    click("許可", row)
    row.locator(".runHeader", has_text="完了").wait_for(timeout=15000)
    print("two steps asked in words, and the answer's place was handed on")

    article(page, name, click, fits, shot)

    click("見本")
    page.get_by_text("模擬専用").wait_for()
    fits()
    click("この Cc")
    page.locator(".sheet", has_text="ask-" + name).wait_for()
    assert phone or page.locator(".mobile").count() == 0
    assert not failures, failures


if __name__ == "__main__":
    shots = sys.argv[2] if len(sys.argv) > 2 else None
    with subprocess.Popen([sys.argv[1], "--live"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as server:
        try:
            address = "http://127.0.0.1:" + server.stdout.readline().strip() + "/ana/workflows"
            with sync_playwright() as pw:
                browser = pw.chromium.launch(executable_path=shutil.which("chromium"))
                for w, h, scheme in [(1360, 900, "light"), (390, 844, "light"), (320, 640, "dark")]:
                    print(w, h, scheme)
                    tab = browser.new_page(viewport={"width": w, "height": h}, color_scheme=scheme)
                    exercise(tab, address, f"check-{w}", shots)
                    tab.close()
                browser.close()
        finally:
            server.stdin.close()
