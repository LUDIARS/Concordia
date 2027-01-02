# 画面を開くホスト (`settings-web-hosts`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

開発用の画面だけの設定です。C++ 版の Cc は、できあがった画面を自分で配るので使いません。

開く所: `/ui#settings-web-hosts`

必須パーツ:

- `web-host-list`: 外の名前で画面が開けない時に見ます。

## 読む

### `web-hosts.list`

開発用の画面を開いてよいホスト名。段は `read`。使うパーツ: `web-host-list`

**C++ の Cc に、まだ口が無い。** 開発用の画面のサーバだけが使う設定で、C++ 版の Cc はできあがった画面を自分で配る。 想定する口: `GET /v1/admin/web-hosts`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `allowed_hosts` | 文字の並び | 必ず |

## 行う

### `web-hosts.set`

開発用の画面を開いてよいホスト名を入れ替える。段は `human`。行う前に確かめる。使うパーツ: `web-host-list`

**C++ の Cc に、まだ口が無い。** 開発用の画面のサーバだけが使う設定で、C++ 版の Cc はできあがった画面を自分で配る。 想定する口: `PUT /v1/admin/web-hosts`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `allowed_hosts` | 文字の並び | 必須 | 入力欄「開いてよいホスト名」、`{$input.allowed_hosts}` |

答えの中身は使わない。行えたかどうかだけを見る。

## 移る先

`#settings`、`/settings`
