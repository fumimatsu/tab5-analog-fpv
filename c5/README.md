# Tab5 WATCH4 拡張

[English setup](../docs/build.md#build-watch4-for-the-xiao)

[C5VRX by Twotoz and the C5VRX contributors](https://github.com/Twotoz/C5VRX) の [5.0.633](https://github.com/Twotoz/C5VRX/tree/ba945b0e516c99e62250d20e41807caa6dc30fc4) を基にした非公式の変更です。[公式サイト](https://twotoz.github.io/C5VRX/) に C5VRX Discord の招待があります。上流の GPLv3 のライセンスと出典を維持します。

- 起動画面は本家のロゴを使わず、`WATCH4 UNOFFICIAL` と表示します。進捗バーと校正の通知は維持します。
- `main/console.c` に WATCH4 の識別子と数字のパケット入力を追加します。 Tab5 と同じ `main/watch_wire.h` を使います。
- `main/control.c` に4局1周の測定と一時選局を追加します。既存の RF 制御、利得処理と走査線の自己相関による映像検出を使用します。巡回後は元の局に戻ります。既存の手動選局はそのままです。
- `main/receiver.c` では巡回ごとの一時停止イベントをログに書き込みません。標準の飛行ログと校正の仕組みは残ります。WATCH4 の選局は NVS に保存しません。
- 上流の端子、復調、D10 クロック、パーティション構成を維持します。送信機能は追加しません。

## ビルド

ESP-IDF 6.0.2、通常版 XIAO ESP32-C5 用。Tab5 の ESP-IDF 環境とは別に実行してください。上流のビルド手順は [公式 README](https://github.com/Twotoz/C5VRX/blob/ba945b0e516c99e62250d20e41807caa6dc30fc4/README.md) を参照してください。

```powershell
git clone --depth 1 --branch c5vrx5-v5.0.633 https://github.com/Twotoz/C5VRX.git .local/upstream
python c5/prepare.py .local/upstream .local/watch
Set-Location .local/watch
idf.py build
```

生成先の `main` 以下は再生成時に上書きされます。ローカルの変更は元の追加ファイル側で管理してください。C5 用イメージを Tab5 に書き込むことはできません。Tab5 用の書き込みツールは C5 には対応しません。

## 既存の 5.0.633 から更新

書き込み前に C5 の現状を個体ごとにバックアップし、読み戻して確かめます。通常版 8 MiB の実機では、公式 5.0.633 のブートローダーと領域表を照合し、`factory` の開始位置が `0x10000`、サイズが `0x300000`、後続が `flightlog` であることを確認しました。別構成からの移行はこの手順の対象外です。

Tab5 の **STOP** を押して `USB-A OFF` を確認し、C5 の USB を Tab5 から抜いて PC に差し替え、シリアルモニターを閉じます。上のビルド直後に、同じ作業ディレクトリから C5 のポートを指定します。上流ツールの `--app-only` は `build/flash_app_args` を使います。バックアップや領域表の照合はこのコマンドには含まれません。

```powershell
# COM6 は例。接続した XIAO ESP32-C5 のポートに合わせます。
python ../upstream/tools/flash.py COM6 --build build --app-only
```

- `T` で `C5VRX5 version=5.0.633-watch.3 watch4=1` と保存局を読み、`SAMPLE_CLOCK enabled=1 requested=1 gpio=10 hz=40000000 dac_bit2_gpio=7 reboot=0` を確認します。設定が OFF の場合は C5 の Clock Pin D10 を ON にして電源を入れ直します。
- 戻す場合は退避した同じ個体のアプリ、または同じ領域表の公式 5.0.633 アプリを元の位置へ戻します。全体を復元すると退避後の設定や記録も失われます。Tab5 の LIVE / TEST は公式版でも使えます。
- PC から C5 の USB を抜き、停止中の Tab5 の USB-A へ接続します。Tab5 の v0.7.0 以降は起動すると自動で給電と4局巡回を開始します。停止中からは **AUTO** で開始します。配線と操作は [Tab5 側の説明](../README.ja.md) を参照してください。

## 診断

1局の指定は一時的です。巡回は1要求につき1周だけ実行し、元の局と利得に戻してから応答します。受信再開後には通常の自動利得調整が働きます。`T` の `WATCH4 replies` は送信を試みた回数、`waits` は USB 送信待ち、`tx_errors` は期限超過回数です。Tab5 で受理された巡回数は `TAB5_WATCH rounds` を使います。

`W4 refused BUSY` / `PAUSE` は位相調整などの処理と重なった場合です。`TUNE` / `RESTORE` は選局・元の局への復帰、`SAMPLE` は波形の取得、`REQUEST` / `RANGE` は要求または測定値の検査失敗を示します。
