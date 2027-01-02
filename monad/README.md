# MONAD (Cc 自身の画面)

画面が使うインターフェース、画面ごとに要る IN/OUT、画面の実装を、この 1 か所にまとめて置く。書式は AIFormat の [`FORMAT_SCREEN.md`](https://github.com/LUDIARS/AIFormat/blob/main/FORMAT_SCREEN.md)、約束は [`spec/feature/declarative-ui.md`](../spec/feature/declarative-ui.md)。

| 所 | 中身 | だれが書くか |
|---|---|---|
| `interface/concordia.operations.json` | 画面から使える操作の全部 (名前、段、入力)。C++ の操作の表 (`native/src/interfaces/catalog*.cpp`) から作る | 作る物 |
| `interface/answers/*.json` | 上の操作の、答えの形と断りの語 | 手で書く。本物の Cc の答えと照らして検査する |
| `interface/planned/*.json` | 画面は要るが、C++ の Cc にまだ口の無い操作。段、入力、答え、断り、想定する口、訳。口を作る人への仕様になる | 手で書く |
| `interface/concordia.planned.json` | 上を、レンダラが読む形にした物 | 作る物 |
| `io/<シーン>.md`・`.json` | シーンごとの IN/OUT。何を渡し、答えのどの欄を使い、どう断られるか。宣言と操作の形から割り出す | 作る物 |
| `screens/` | 宣言。まとめ (`control.app.json`)、シーン、パーツ | 手で書く |
| `web/` | レンダラ。`declaration.js` `screen.js` `screen.css` `check.mjs` `declarative-ui.schema.json` は AIFormat の写しで、ここでは直さない。`page.js` `draws.js` `cc.css` は Cc の物 | 手で書く |
| `today/*.json` → [`今ある画面との対応.md`](今ある画面との対応.md) | 今ある画面と、シーンの対応 | 左は手で書き、右は作る物 |
| `tools/` `tests/` | 検査と、作る物の書き出し、本物の Cc を使う試験 | |

画面の口 (`/ui/v1/…`) の C++ は `native/src/declarative_ui/` にある。

## 画面を足す・変える

1. 使う操作が `interface/concordia.operations.json` に無ければ、C++ に口があるかを見る。あれば `native/src/interfaces/catalog_screens_*.cpp` に 1 行足す。無ければ `interface/planned/` に書く。
2. 答えの形を `interface/answers/` に書き、`tests/answers/` に見本を足す。
3. `screens/` にパーツとシーンを書く。シーンには、必須パーツ (`needs`) を、何のために要るかと一緒に書く。開く所は、入口のシーン (`hub-*.scene.json`) か、一覧のパーツに書く。メニュー (`control.app.json` の `scenes`) は増やさない。
4. 書き直して、確かめる。

```sh
cmake --build build/native --target concordia concordia_test_declarative_ui_operations
CONCORDIA_UPDATE_UI=1 <ビルド先>/…/concordia_test_declarative_ui_operations   # 操作の一覧を書き直す (表を変えた時だけ)
node monad/tools/build.mjs --write                                              # 検査して、io/ などを書き直す
node monad/tests/answers.mjs --concordia <concordia> --group <まとまり>           # 本物の Cc の答えと照らす
node monad/tests/browser.mjs --concordia <concordia> --chrome <chrome> --out <所>   # 全部を Chrome で開き、写しを残す (CI が回す)
```

検査 (`node monad/tools/build.mjs`) が落とす物: 書式に合わない宣言、無い操作・無い入力・足りない入力、受ける型に合わない値、**答えに無い欄**、言い換え表に無い値、断りの言い換えの漏れ、欠けた必須パーツ、どこにも置いていないパーツ、古くなった `io/`、対応表に無い今ある画面、メニューからたどり着けないシーン、「まだ動かない画面」の分け違い。

## 答えの形の書き方 (`answers/` と `planned/`)

```json
{
  "teams.list": {
    "output": { "teams": [{ "id": "text", "name": "text", "status": "=active|archived", "created_at": "ms", "goal?": "text?", "members": ["text"] }] },
    "errors": ["teams_unavailable"]
  }
}
```

| 書き方 | 意味 |
|---|---|
| `"text"` `"text:200"` `"integer"` `"number"` `"flag"` | 文字、200 文字までの文字、整数、数、真偽 |
| `"iso"` `"ms"` `"sec"` | 時刻。ISO 8601 の文字、ミリ秒の整数、秒の整数 |
| `"=a\|b"` | 決まった語のどれか |
| `"any"` | 形の決まらない値。画面がその中の欄を見ない時だけ使う |
| `"text?"` | `null` の時がある |
| `"名前?": …` | その項目が付かない時がある |
| `[…]`、`[…, "?"]` | 並び、`null` の時がある並び |
| `{ "?": true, … }` | `null` の時がある組 |
| `{ "*": "integer" }` | 名前の決まらない組 |

`planned/` の 1 件は `level` `about` `input` (同じ書き方) `output` `errors` `route` (想定する口) `why` (なぜ無いか) を持つ。C++ に口ができると検査が落ちるので、`answers/` へ移す。

## 守る事

- 画面の側で許可を足さない。行えるかどうかは、元の口 (`/v1/…`) が決める。
- 人だけの操作 (`human`) には `screen` (今の画面の道) を書く。`own` のパーツの中では要らない。取り返しのつかない操作と、ほかの人に届く操作には `confirm` を書き、何がどうなるかを値で見せる。
- 画面だけが使う操作は、操作の表で `screen(…)` に包む。CLI、MCP、鍵、Cc の AI、個人の画面には出ない。それを読むパーツは `own` にする。
- 秘密の値を、宣言の画面で見せない。入れる欄も作らない (書式に、伏せて入れる欄がまだ無い)。今の画面へのリンクにする。
- まだ口の無い操作を、動くように見せない。レンダラが「口がありません」と出す。
