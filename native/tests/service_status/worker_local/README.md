# Muse 実装入口　親Ccと起動ワーカー
[親Cc・ExのARM64配備前検収と復旧手順](ORIGIN.ja.md)

draft / UX-CC-W1・W4・W5。ここは製品の接続先を有効にしない参照実装。子から接続して自分宛の処理を受け取り、承認・資格・能力の不足時は実行を止める。製品の実装はワーカー担当が所有する。

## 実装順と確認先
1. [設定例](pair/worker.example.json)は読み方を示すサンプル。無効のまま使い、実サーバーや資格を入れない。[端末UI](HTTP.ja.md)はloopbackだけ。登録リンクを開かずローカルで解析する。Cr発行の主体・組織・環境とnodeを紐付け、IDだけでは認証しない。
2. [親子契約](pair/MUSE.ja.md)と[固定ベクトル](pair/vectors.json)に従って子からWSSを開く。[親側](pair/parent_transport.py)の通信相手は[合成子と本社](pair/lab.py)。子の受信例はChild.receive、C++23判定は[gate.cpp](pair/gate.cpp)。自身の検証済み定義からpinを作り、受信データから信頼条件を生成しない。認証失敗や版不一致では即停止する。
3. 受信キューはorg・node・runId単位で永続化し、内容の異なる同一IDを拒否。seqと原文を同一トランザクションで確定してからACKする。復旧は未ACKの穴を含めて照合。経路切替は同一キーを使う。WSS断時だけ即応答GET。Comet、長ポーリング、SSEは禁止。
4. 配信ACKと実行は別。承認の有効性・定義hash・runId・stepId・主体・宛先・scopeを毎回本社で再認可。短命委譲はメモリのみ。発行停止中は「本社の実行資格待ち」。実行予約以後に結果が不明なら同じIDで照会し、再実行しない。取消・失効後の新規実行は禁止。再登録は新しいnodeとし、旧割当を転用しない。秘密を保存しないcold startでは再認証が必要。
5. [外部API](pair/ACTION.ja.md)と[購読・TLS境界](pair/EXTERNAL.ja.md)は別入口。親子のJSON配送、外部APIのPortusバイナリ試験、正式なサービス間SFPC v4を区別する。外部APIの操作番号はCOMMAND 65001、SUBSCRIBE 65002、ACK 65003で試験専用。接続時のCr証票に32桁小文字hexのconsumerを含める。同一consumerの再接続だけが累積ACKを引き継ぐ。REQUESTのparamsはvectors.jsonのcommand、subscribe、eventAckを使用。SFPCの正規番号には割り当てない。

## 製品への接続点と対象外
| 参照 | 役割 |
|---|---|
| #25 c3c803a6 | compile_skills、execute、read_chainと判断カードを再利用。起動を受領だけで確定しない |
| #26 d79d5d46 | 編集した定義と版を固定。画面上のサンプルを実行許可と扱わない |
| #29 c2a04317 | session_run_targets.idと検証状態、workflow、実行台帳。現行claude-cloud限定を維持。未承認のMuse/Grokマッピングは試験専用 |
| このディレクトリ | 非公開loopback試験。試験の状態・資格発行・決裁・providerは合成。親子検収でのみ固定の /usr/bin/true を使用。実外部送信なし |

製品化には正式Cr、実カード、分散台帳の排他・世代・承認失効、端末再認証、実際のproviderと配信先、CloudFrontとCloudflareの経路・ログ到達確認が必要。合成UIの管理者と試験用の一時鍵を製品に転用しない。テスト中のログ・SQLite・画像をリポジトリに加えない。

## Linuxでの互換試験
Python 3.12、g++ 14、OpenSSL、/usr/bin/chromium、nlohmann/json.hppが必要。pair/requirements.txtを専用venvで使用。DEPSは以下の固定ファイルを準備した絶対パス。check_action.shで[SHA256](pair/action-deps.sha256)を検証する。テスト自体は依存をダウンロードしない。
- [Portus](https://github.com/LUDIARS/Portus/tree/32659970a4f9f148aab6de10033bbf2ea40adcc7/cpp) の include/portus/service_frame.hpp、src/chain/service_frame.cpp と service_bytes.hpp を DEPS/portus/ に置く。
- [Lorica](https://github.com/LUDIARS/Lorica/tree/bf6e494bb709b9c567e1f73c40968e35553dffe1/include/lorica) の byte_order.hpp、byte_reader.hpp、checked_integer.hpp、concepts.h を DEPS/lorica/ に置く。

```bash
cd native/tests/service_status/worker_local
python3 -m venv /tmp/cc-link-env
source /tmp/cc-link-env/bin/activate
python -m pip install -r pair/requirements.txt
export DEPS=/absolute/path/to/deps
export NLOHMANN_INCLUDE=/usr/include
export OUT="$(mktemp -d)/results"
bash pair/check_all.sh
```

合格条件はローカル権限と設定復元、2子接続、発行停止中の起動0、復帰後各runで1回、未ACK再送、304・429、外部APIの同一run、状態変化時だけのpush、失効・異なる対象・破損フレーム拒否。時刻やUUIDは固定しない。既存製品の設定は変更されず、試験listenerは終了時に閉じる。
