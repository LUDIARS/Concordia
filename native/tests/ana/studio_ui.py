"""Run with Python Playwright, Chromium and the path to concordia_ana_studio_test_host."""
import json
from pathlib import Path
import shutil
import subprocess
import sys

from playwright.sync_api import sync_playwright


def check_contract(host, page):
    page.get_by_text("プレビュー", exact=True).click()
    page.get_by_text("構造化データ", exact=True).click()
    data = json.loads(page.locator("dialog pre").inner_text())
    assert data["active"] is False
    fixture = Path(__file__).parents[2] / "src/ana/surface/studio/example.json"
    native = json.loads(fixture.read_text(encoding="utf-8"))
    native["flow"] = data["flow"]
    for key, value in data["pins"].items():
        assert value == native["pins"][key]
    subprocess.run([host, "--check"], input=json.dumps(native), text=True, check=True)
    page.keyboard.press("Escape")
    return data


def contrast(page):
    ratios = page.locator(".sheet .type").evaluate_all("""nodes => nodes.map(n=>{
        function luminance(color) {
            const linear = color.match(/\\d+/g).slice(0,3).map(v=>v/255)
                .map(v=>v<=0.04045?v/12.92:((v+0.055)/1.055)**2.4);
            return 0.2126*linear[0]+0.7152*linear[1]+0.0722*linear[2];
        }
        const fg = luminance(getComputedStyle(n).color);
        const bg = luminance(getComputedStyle(n.closest('.sheet')).backgroundColor);
        return [n.textContent,(Math.max(fg,bg)+0.05)/(Math.min(fg,bg)+0.05)];
    })""")
    print("contrast", [(k, round(v, 2)) for k, v in ratios])
    assert all(v >= 4.5 for _, v in ratios)
    assert {"決定的処理", "人間承認", "AIに委託", "外部アクション"} <= {k for k, _ in ratios}


def exercise(host, page, url):
    failures, requests = [], []
    page.on("pageerror", lambda err: failures.append(str(err)))
    page.goto(url)
    page.get_by_role("link", name="ワークフロー").click()
    page.on("request", lambda r: requests.append((r.method, r.url)))
    page.set_default_timeout(3500)

    def click(name):
        page.get_by_role("button", name=name, exact=True).click()

    def fits():
        assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")

    def run(number):
        return page.locator(f'[data-run="{number}"]')

    def test(scenario="ok"):
        click("テスト")
        page.get_by_label("テスト条件").select_option(scenario)
        click("模擬実行")
        fits()
        return page.locator(".run").first

    fits()
    data = check_contract(host, page)
    initial = data["flow"]
    policy = data["accessRequirements"][3]
    assert policy == {"operation": "conexus.message.send", "credentialRef": "mock-b4d7",
                      "scope": ["conexus.message.send"], "approval": "human", "expiresAt": None}
    phone = page.viewport_size["width"] < 780
    assert page.locator("aside").count() == (0 if phone else 1)
    page.locator("[data-step=send]").click()
    if phone:
        # The detail opens right under its card and folds again.
        assert page.evaluate("document.querySelector('[data-step=send]').nextElementSibling.tagName") == "ASIDE"
        click("たたむ")
        assert page.locator("aside").count() == 0
        page.locator("[data-step=send]").click()
    page.get_by_text("必要な権限", exact=True).click()
    assert "資格未発行" in page.locator("aside").inner_text()
    page.locator("[data-step=check]").click()
    assert initial["states"][3]["decision"]["role"] == "owner"
    assert initial == json.loads((Path(__file__).parents[2] / "src/ana/surface/studio/example.json").read_text(encoding="utf-8"))["flow"]
    page.get_by_label("入力元").select_option("")
    assert page.get_by_text("テスト", exact=True).is_disabled()
    assert "未接続" in page.locator("aside").inner_text()
    page.get_by_label("入力元").select_option("extract")
    click("上へ")
    assert page.get_by_text("保存", exact=True).is_disabled()
    assert page.get_by_label("入力元").locator("option").count() == 1
    click("下へ")
    page.get_by_label("条件外").select_option("error")
    assert "失敗" in page.locator(".branch").inner_text()
    assert "条件の不一致" in test("excluded").inner_text()
    click("エディター")
    page.get_by_label("条件外").select_option("stop")
    click("共有条件を確認の後に追加")
    page.locator(".choice").filter(has_text="AIに委託").click()
    assert "未設定" in page.locator("aside").inner_text()
    fits()
    contrast(page)
    click("削除")
    click("削除する")
    assert not page.locator("[data-step=ai]").count()
    print("mapping, order, add, delete, condition, unknown model OK")
    prompt = page.get_by_label("文章で作成")
    prompt.fill("レシートの合計をAI判断後に共有")
    click("カード案を作る（模擬）")
    click("キャンセル")
    assert prompt.input_value() and not page.locator("[data-step=ai]").count()
    click("カード案を作る（模擬）")
    click("案を複製して編集")
    page.get_by_label("要約").fill("共有条件との一致を判定")
    assert "一致を判定" in page.locator(".mine").inner_text()
    assert len(check_contract(host, page)["flow"]["states"]) == 9
    click("保存")
    assert not page.evaluate("localStorage.length")
    click("この端末に新しい版を保存")
    page.locator(".narrow").wait_for()
    page.reload()
    click("ワークフロー一覧")
    page.get_by_text("確認して読込", exact=True).first.click()
    click("複製して編集")
    assert page.get_by_label("要約").input_value() == "共有条件との一致を判定"
    click("保存")
    click("この端末に新しい版を保存")
    page.locator(".narrow").wait_for()
    page.locator(".narrow").wait_for()
    print("proposal, copy, native checks, append-only save, reload OK")
    click("エディター")
    card = test("model")
    assert "失敗" in card.inner_text()
    page.get_by_text("エラー詳細", exact=True).click()
    assert "boolean" in card.inner_text()
    click("型を再検証して模擬再開")
    assert "承認待ち" in card.inner_text()
    click("却下")
    assert "受付 1 件" not in card.inner_text()
    click("エディター")
    card = test("error")
    assert "承認待ち" in card.inner_text()
    click("模擬承認して再開")
    assert "照合結果が不明" in card.inner_text()
    click("照合して模擬再開")
    assert card.inner_text().count("受付 1 件") == 1
    assert "8/8" in card.inner_text()
    assert "承認待ち" in run(8).inner_text()
    assert "型が不一致" in run(9).inner_text()
    for i in (2, 3, 4, 5, 6):
        run(i).locator(".runHeader").click()
        click("確認して模擬再開")
        assert "模擬再開" in run(i).inner_text()
    fits()
    print("approval, denial, AI type error, reconciliation without resend, isolated runs, waits OK")
    click("ワークフロー一覧")
    click("新規作成")
    assert page.get_by_text("テスト", exact=True).is_disabled()
    click("レシートが確定したらの後に追加")
    page.locator(".choice").filter(has_text="合計金額を取得").click()
    assert check_contract(host, page)["flow"]["initial"] == "extract"
    assert "2/2" in test().inner_text()
    assert not failures, failures
    assert requests == [("GET", url+"/workflows")], requests
    print("new draft, fixed count, no network except reload, no page errors OK")


def namespace_and_file(page, url):
    page.set_default_timeout(5000)
    page.goto(url + "/workflows")
    requests = []
    page.on("request", lambda r: requests.append(r.method))

    def click(name):
        page.get_by_role("button", name=name, exact=True).click()

    def select(group):
        page.get_by_label("グループで絞り込み").select_option(group)

    def upload(content):
        page.get_by_label("起動ファイル").set_input_files(
            {"name": "sample.json", "mimeType": "application/json", "buffer": content})

    def prepared():
        page.get_by_text("検査済み ・ 未起動").wait_for()
        assert page.get_by_text("1件を模擬起動").is_disabled()
        page.get_by_role("checkbox").check()
        click("1件を模擬起動")

    click("ワークフロー一覧")
    select("foundation")
    assert page.get_by_text("ファイル起動", exact=True).count() == 0
    click("確認して読込")
    click("複製して編集")
    assert page.get_by_text("テスト", exact=True).is_disabled()
    click("名前を変更")
    page.get_by_label("グループ名").fill("personal")
    page.get_by_label("ワークフロー名").fill("RECEIPT-TOTAL-LINE")
    click("変更")
    page.get_by_text("同じグループにこの名前があります。").wait_for()
    page.get_by_label("グループ名").fill("foundation")
    page.get_by_label("ワークフロー名").fill("receipt-total-line")
    click("変更")
    click("保存")
    click("この端末に新しい版を保存")
    page.locator(".narrow").wait_for()
    assert "foundation/receipt-total-line" in page.locator("body").inner_text()
    select("personal")
    assert "foundation/" not in page.locator(".sheet").first.inner_text()
    click("ファイル起動")
    with page.expect_download() as download:
        click("合成ファイルを保存")
    raw = download.value.path().read_bytes()
    payload = json.loads(raw)
    assert payload["request"]["flow"] == "receipt-total"
    for invalid in [b"{", b" " * 4097, b'{"rev":1,' + raw[1:],
                    json.dumps({**payload, "rev": 99}).encode(),
                    json.dumps({**payload, "extra": True}).encode(),
                    json.dumps({**payload, "credentialRef": "mock-9874"}).encode(),
                    json.dumps([payload]).encode(),
                    json.dumps({**payload, "request": {**payload["request"], "inputs": {"event": 1280}}}).encode()]:
        upload(invalid)
        page.locator("dialog .issue").filter(has_text="検査失敗").wait_for()
        assert "検査失敗" in page.locator("dialog").inner_text()
    upload(raw)
    page.get_by_text("検査済み ・ 未起動").wait_for()
    click("キャンセル")
    click("実行一覧")
    assert page.locator(".run").count() == 9
    for _ in range(2):
        click("ワークフロー一覧")
        select("personal")
        click("ファイル起動")
        upload(raw)
        prepared()
        assert page.locator(".run").count() == 10
        click("状態照会")
        assert "Pending" in page.locator("dialog").inner_text()
        assert "mock-10" in page.locator("dialog").inner_text()
        page.keyboard.press("Escape")
    click("模擬承認して再開")
    click("状態照会")
    assert "completed" in page.locator("dialog").inner_text()
    page.keyboard.press("Escape")
    click("ワークフロー一覧")
    select("personal")
    click("確認して読込")
    click("複製して編集")
    click("名前を変更")
    page.get_by_label("グループ名").fill("other")
    page.get_by_label("ワークフロー名").fill("renamed")
    click("変更")
    assert check_contract(sys.argv[1], page)["flow"]["flow"] == "receipt-total"
    click("テスト")
    click("模擬実行")
    select("personal")
    assert page.locator(".run").count() == 10
    select("other")
    assert page.locator(".run").count() == 1
    assert "other/renamed" in page.locator(".runHeader").inner_text()
    click("ワークフロー一覧")
    select("game-testing")
    click("確認して読込")
    click("複製して編集")
    page.locator("[data-step=evaluate]").click()
    page.get_by_label("要約").fill("合成の評価")
    assert "合成の評価" in page.locator(".mine").inner_text()
    click("保存")
    click("この端末に新しい版を保存")
    select("game-testing")
    page.get_by_text("ファイル起動", exact=True).first.click()
    with page.expect_download() as game:
        click("合成ファイルを保存")
    upload(game.value.path().read_bytes())
    prepared()
    assert "Pending" in page.locator(".runHeader").first.inner_text()
    click("合成観測を追加して模擬再開")
    assert "未設定" in page.locator(".history").inner_text()
    click("合成評価を確認して模擬再開")
    assert "不確実性" in page.locator(".history").inner_text()
    click("状態照会")
    assert "completed" in page.locator("dialog").inner_text()
    page.keyboard.press("Escape")
    print("autoplay input, version, file, Pending, synthetic trace, AI evaluation and result OK")
    assert not requests, requests
    assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
    print("identity, rename, duplicate, filters, unbound Revisor, 8 invalid files, consent, idempotency, status OK")


if __name__ == "__main__":
    binary = sys.argv[1]
    with subprocess.Popen([binary], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as server:
        try:
            address = "http://127.0.0.1:" + server.stdout.readline().strip() + "/ana"
            with sync_playwright() as pw:
                browser = pw.chromium.launch(executable_path=shutil.which("chromium"))
                for w, h, scheme in [(1360, 900, "light"), (390, 844, "light"), (320, 640, "dark")]:
                    print(w, h, scheme)
                    tab = browser.new_page(viewport={"width": w, "height": h}, color_scheme=scheme)
                    exercise(binary, tab, address)
                    tab.close()
                    tab = browser.new_page(viewport={"width": w, "height": h}, color_scheme=scheme)
                    namespace_and_file(tab, address)
                    tab.close()
                browser.close()
        finally:
            server.stdin.write("\n")
            server.stdin.flush()
