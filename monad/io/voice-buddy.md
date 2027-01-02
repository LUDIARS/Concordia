# イオ (`voice-buddy`)

<!-- node monad/tools/build.mjs が作る。手で直さない -->

声で話す AI の様子です。声で話すのは、マイクとスピーカーが要るので、今の画面で行います。イオは手元の PC で動くので、C++ 版の Cc ではつながりません。

開く所: `/ui#voice-buddy`

必須パーツ:

- `voice-state`: 聞いているかと、出そうとしている依頼を見ます。

## 読む

### `io.status`

イオ (声で話す AI) の様子。段は `read`。使うパーツ: `voice-state`

**C++ の Cc に、まだ口が無い。** イオは手元の PC で動く別のサービスで、C++ 版の Cc はまだつないでいない。 想定する口: `GET /v1/io/status`

渡す物は無い。

| 受け取って使う欄 | 型 | 必ずあるか |
|---|---|---|
| `audio_source` | `device` `remote` | 必ず |
| `avatar` | `sleeping` `listening` `thinking` `speaking` `confirming` `unavailable` | 必ず |
| `persona.source` | `histrio` `fallback` | 必ず |
| `proposal_id` | 文字 (空あり) | 必ず |
| `wake_names` | 文字の並び | 必ず |

断り:

- `io_unconfigured`: この Cc は、イオとつながっていません。

## 行う

### `io.cancel`

イオが読み上げて確かめている依頼を、出さない。段は `human`。使うパーツ: `voice-state-view`

**C++ の Cc に、まだ口が無い。** イオは手元の PC で動く別のサービスで、C++ 版の Cc はまだつないでいない。 想定する口: `POST /v1/io/proposals/:id/cancel`

| 渡す物 | 型 | 必須 | 中身 |
|---|---|---|---|
| `id` | 文字、40 文字まで | 必須 | `{$props.io.proposal_id}` |

答えの中身は使わない。行えたかどうかだけを見る。

断り:

- `io_unconfigured`: この Cc は、イオとつながっていません。
- `invalid_proposal_id`: この依頼は、もうありません。

行えた時の答えは 204 で、中身が無い。

## 移る先

`/voice`
