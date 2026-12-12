# データの扱い

ベータ版のため、この文書の内容と動作は予告なく変更されることがあります。

## 1. 通信

- BveLightUE は、ふだんはインターネットやほかの PC と通信しません。
- 通信するのは、設定画面の「NVIDIA DLSS を入れる」の窓で、利用者が「ライセンスを読み込む」か「ダウンロードして入れる」を押したときだけです（[操作説明書](USER_GUIDE.md) 5.8）。
  - つなぐ先: GitHub（`github.com` の NVIDIA-RTX/Streamline のリリースと、GitHub がファイルの配布に使うサーバー）。HTTPS だけです。
  - 送るもの: ファイルを取りにいくための普通の要求（取る範囲と、`BveLightUE-DLSS-installer` という名前）だけです。BVE、路線、PC の情報は送りません。
  - 取るもの: NVIDIA Streamline SDK 2.14.16 の書庫のうち、ライセンスの文と必要な DLL だけ。
- AMD FSR は通信しません。FSR のファイルはもともと配布物に入っていて、ダウンロードや更新はしません。
- 入れた DLSS（d3d9.dll のフレーム生成と、描画アプリの DLSS）は、NVIDIA のファイルを自分でダウンロードしたり更新したりしない設定で使います。
- 自作部分のうち、通信の処理があるのは上の窓（設定画面の `DlssInstall`）だけです。
- 描画アプリには、Unreal Engine のクラッシュ報告を送るプログラム（CrashReportClient）を入れていません。
- 配布物の描画アプリは出荷用の構成（Shipping）で、ネットワークの待ち受けの口を開きません（開発用の構成にある Unreal Insights の口がありません）。そのため、Windows ファイアウォールの確認も出ません。
- 利用状況の収集（テレメトリー）や、自動更新の機能はありません。

## 2. PC の中でのやり取り

- d3d9.dll と描画アプリは、同じ PC の中だけで、共有メモリと GPU の共有テクスチャを使ってやり取りします。
- やり取りするのは、BVE が描こうとしている景色のデータ（形、テクスチャ、カメラの位置、時刻など）です。
- このデータはメモリの中だけにあり、BVE や描画アプリを閉じると消えます。

## 3. PC に書き込むファイル

| 場所 | ファイル | 中身 | いつ |
|---|---|---|---|
| BVE のフォルダの `BveLightUELogs` | `BveLightUE_native_<日時>.log` など | 動作の記録。読み込んだシナリオ・路線のファイルの場所と名前、GPU の名前、エラーなど。開発用のキーを設定して使ったときは、比較画像と 1 コマの記録も | BVE を起動するたび。古いものは起動のたびに消し、新しい方から 10 回分を残します（`[Log] DeleteOld`、`KeepRuns`。消すのは BveLightUE が名前を付けたファイルだけ） |
| BVE のフォルダの `BveLightUELogs\Streamline` | NVIDIA Streamline のログ | NVIDIA DLSS を入れて、DLSS のフレーム生成を使ったときの Streamline の動作の記録 | DLSS のフレーム生成を使って BVE を起動するたび。新しい方から 10 個を残します |
| BVE のフォルダの `BveLightUEExport` | glTF のファイル | 景色の書き出し（路線・車両のデータの複製。4 章） | 開発用の書き出しキーを設定して押したときだけ |
| `%LOCALAPPDATA%\BveLightUE\Saved` | Unreal Engine の設定とクラッシュの記録。NVIDIA DLSS を入れたときは Streamline のログ（`Saved\Logs\Streamline`）も。配布物の描画アプリは出荷用の構成（Shipping）なので、Unreal Engine のログは書きません | 描画アプリの動作の記録。ファイルの場所を含むことがあります | 描画アプリが動くたび |
| シナリオファイルの隣 | `<シナリオ名>.bvelightue.ini` | 方角を尋ねる窓で答えた列車の向き | 方角の窓で答えたとき |
| マップファイルの隣 | `<マップ名>.bvelightue.ini` | 「この路線では尋ねない」の設定 | 方角の窓で選んだとき |
| BVE のフォルダの `BveLightUEScenarios` | `<シナリオ名>_<番号>.bvelightue.ini` | 上の 2 つを、シナリオの隣に書けなかったときの保存先 | 同上 |
| BVE のフォルダ | `bvelightue.ini` | 設定画面で変えた設定 | 設定画面で変えたとき |
| BVE のフォルダの `BveLightUE-DLSS`（入れ替え・削除の途中は `BveLightUE-DLSS.old`、`BveLightUE-DLSS.new`、`remove.pending`） | NVIDIA の DLL、NVIDIA のライセンスの文、`install.ini`（何をいつ入れたか） | 利用者が入れた NVIDIA DLSS | DLSS を入れたとき、外したとき |

- BVE のフォルダに書き込めないとき（BVE を `C:\Program Files` に置いて、管理者でなく起動したときなど）は、上の表の「BVE のフォルダ」のものを、代わりに `%LOCALAPPDATA%\BveLightUE` に書きます（`BveLightUELogs`、`BveLightUEExport`、`BveLightUEScenarios`、`bvelightue.ini`）。
  - `bvelightue.ini` は、初めてのときに BVE のフォルダのものをここに写し、それからはこの写しを読み書きします。写すのは 1 度だけです（[操作説明書](USER_GUIDE.md) 6.1）。
  - NVIDIA DLSS は BVE のフォルダに入れるものなので、この場合は、BVE を管理者として起動したときだけ入れられます（設定画面にそう出ます）。入れた後は、ふつうに起動しても使えます。
- ログには、ファイルの場所が書かれます。シナリオや BVE をユーザーフォルダに置いている場合、場所に Windows のユーザー名が含まれます。
- 不具合の報告でログを公開するときは、ユーザー名などを消してから公開してください。
- BveLightUE は、路線・車両・シナリオのファイルを書き換えません。BveTs.exe、SlimDX.dll も書き換えません。

## 4. 路線のデータの書き出し

- 開発用の、景色を glTF に書き出す機能と、1 コマの命令を書き出す機能と、比較画像を保存する機能は、既定では切ってあります（`[Export] Key=0`、`[Phase0] DumpKey=0`、`[Render] CompareKey=0`。キーを設定したときだけ働きます）。
- 書き出したファイルには、路線・車両のデータの複製が含まれます。設定を変えて使う場合も、データの作者の規約に反して配布しないでください。

## 5. BVE の中で変えること

- 枠なし全画面を使うと、BVE のメインウィンドウの枠と大きさを変えます。元に戻せます。
- BVE の動作中に、メモリの上でだけ、描画の命令と一部の関数の呼び出しを中継します。ディスク上のファイルは変えません。

## 6. 消し方

- アンインストールの手順は [USER_GUIDE.md](USER_GUIDE.md) にあります。
- 上の表のファイルとフォルダを消せば、BveLightUE が書いたものはすべて消えます（Visual C++ ランタイムを入れたときは、それは Windows の「アプリ」の一覧から消します）。

## 関連文書

- [README](../README.md)
- [利用許諾](EULA.md)
- [操作説明書](USER_GUIDE.md)

---

© 2026 KEIO8000
