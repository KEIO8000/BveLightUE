# ソースからのビルド

ベータ版のため、ビルドの手順とスクリプトは予告なく変更されることがあります。
ふつうに使うだけなら、ビルドは要りません。GitHub の Releases から zip を取ってください（[README](../README.md)）。

ソースコードは、公開リポジトリ https://github.com/KEIO8000/BveLightUE にあります。配布物の zip にはソースは入っていません。この文書のフォルダやファイルの場所は、どれもこのリポジトリの中のものです。

## 1. 必要なもの

| もの | 用途 | 入手先 |
|---|---|---|
| Windows 10 / 11（64 ビット） | — | — |
| Visual Studio 2022 以降の「C++ によるデスクトップ開発」と Windows SDK（dxc.exe、fxc.exe を含むもの） | d3d9.dll とシェーダー | Microsoft |
| .NET Framework 4 の C# コンパイラー（csc.exe） | BveLightUESettings.dll | Windows に付属（`%WINDIR%\Microsoft.NET\Framework64\v4.0.30319`） |
| NVIDIA Streamline SDK のヘッダー | d3d9.dll と BveDLSS プラグイン | このリポジトリに入っています（`ue5/BveLightUE/Plugins/BveDLSS/Source/ThirdParty/Streamline`） |
| Unreal Engine 5.8 | 描画アプリ | Epic Games Launcher など |
| AMD FSR Unreal Engine プラグイン 4.1.2（任意） | 描画アプリの FSR の拡大と、d3d9.dll の FSR のフレーム生成 | AMD の FidelityFX SDK の Releases（https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK 、GPUOpen）。3.4 を参照 |
| PowerShell 7 以降 | ビルド用スクリプト | Microsoft |

- Unreal Engine は Epic Games の Unreal Engine EULA に従って使ってください。このリポジトリには Unreal Engine のファイルは入っていません。
- Streamline SDK はヘッダーだけを使います。Streamline 2.14.16 のヘッダー（MIT ライセンス）をリポジトリに入れてあり、ふだんはそれを使います。ライセンスは [第三者ライセンス表記](THIRD_PARTY_NOTICES.md) の 2.3 にあります。
- NVIDIA の DLL（DLSS、Streamline）と、NVIDIA の DLSS の UE プラグインは、このリポジトリに入っていません。DLSS は、利用者が設定画面から NVIDIA の配布物を入れて使います（[操作説明書](USER_GUIDE.md) 5.8）。描画アプリ側でそれを使うのは、自作の `ue5/BveLightUE/Plugins/BveDLSS` です。
- AMD FSR のプラグインと DLL も、このリポジトリには入っていません（3.4）。`d3d9.dll` と描画アプリは、なくてもビルドできて、FSR が使えないだけです。ただし、配布用の zip を作る `tools/make-dist.ps1` は、FSR のプラグインがないと止まります。

## 2. フォルダの構成

| フォルダ | 中身 |
|---|---|
| `src/BveLightUE` | d3d9.dll（BVE の描画を受け取る部分、C++）と、そのビルド用スクリプト、設定ファイルのひな形 |
| `src/BveLightUESettings` | 設定画面（C#、WinForms） |
| `ue5/BveLightUE` | Unreal Engine 5 の描画アプリのプロジェクト（C++ とマテリアル） |
| `tools/ue5` | 描画アプリのパッケージ用スクリプト、マテリアル作成用の Python |
| `tools/make-dist.ps1` | 配布用の zip を作るスクリプト |
| `docs` | 利用者向けの文書 |
| `licenses-extra` | 配布物の `licenses` フォルダに入れる AMD のライセンス文 2 つ |

## 3. 手順

PowerShell 7 で、リポジトリのフォルダから実行します。

### 3.1 d3d9.dll と BveLightUESettings.dll

```powershell
.\src\BveLightUE\build.ps1 -NoDeploy
```

- できたものは `src\BveLightUE\build` に入ります。
- Visual Studio の場所は `vswhere` で探します。シェーダーは Windows SDK の `dxc.exe` と `fxc.exe` でコンパイルします。
- 別の版の Streamline SDK を使うときは、`-StreamlineSdk <フォルダ>`（`include\sl.h` があるフォルダ）か、環境変数 `STREAMLINE_SDK` で指定します。
- `-NoDeploy` を付けないと、できたものを BVE のフォルダにコピーします。BVE のフォルダ（`BveTs.exe` があるフォルダ）は `-GameDir <フォルダ>` か環境変数 `BVELIGHTUE_GAME_DIR` で指定します。指定しないときは、リポジトリの一番上の `BveTs6` フォルダです。
  - コピーするのは `d3d9.dll`、`BveLightUESettings.dll`、AMD FSR の DLL 2 つ（3.4）です。`bvelightue.ini` と `bvelightue-rules.ini` は、BVE のフォルダにまだないときだけコピーします。

### 3.2 描画アプリ（NVIDIA のファイルなし）

```powershell
$env:UE_ROOT = 'C:\Program Files\Epic Games\UE_5.8'   # Engine フォルダがあるフォルダ
.\tools\ue5\package.ps1 -NoDLSS -Config Shipping
```

- 配布するのは出荷用の構成（Shipping）です。開発用の構成（Development）には、Unreal Insights の記録の操作用の口（TCP 1985）があり、起動すると Windows のファイアウォールの窓が出ます。Shipping にはこの口も、Unreal Engine のログもありません。

- プロジェクトを `ue5\BveLightUE\Saved\NoDLSS\BveLightUE` に写して、NVIDIA のプラグイン（DLSS、StreamlineNGXCommon）があれば外してからビルドします。自作の BveDLSS プラグインは残します。
- 写す先は、Unreal Engine と同じドライブでなければなりません（違うと、exe にエンジンのフォルダの完全なパスが入るため、止まります）。リポジトリがエンジンと別のドライブにあるときは、`-WorkDir <フォルダ>` か環境変数 `BVELIGHTUE_WORK_DIR` で、エンジンのドライブのフォルダを指定します。
- クックの前に、エディター用のターゲット（BveLightUEEditor）もビルドします。
- できたものは `ue5\BveLightUE\Saved\StagedNoDLSSShipping\Windows` に入ります（`-Config` を付けないときは開発用の構成で、`StagedNoDLSS\Windows`）。`-StageDir <フォルダ>` で別の場所にできます。
- `d3d9.dll` と組み合わせる版の番号（リンクの版）を、`linkversion.txt` として描画アプリの隣に書きます。
- NVIDIA の DLL が入っていないこと、Visual C++ ランタイムのインストーラ（`Engine\Extras\Redist\en-us` の `vc_redist.x64.exe`、`vc_redist.arm64.exe`）が入っていることを、最後に確かめます。
- 路線のデータは焼き込みません。焼き込むのは `/Game/BVE/Materials` のマテリアルとエンジンの最小限の部分だけです。

### 3.3 配布用の zip

```powershell
.\tools\make-dist.ps1
```

- `ue5\BveLightUE\Saved\Dist\BveLightUE-<版>\` と、その zip ができます（`-Out <フォルダ>` で別の場所にできます）。同じ名前のフォルダがもうあると止まります。
- 環境変数 `UE_ROOT` が要ります（3.2 と同じ）。
- 描画アプリは、3.2 の Shipping のものを使います（`-Config Development` で開発用のものにできます）。
- 版は `src\BveLightUE\src\common.h` の `kProductVersion` と、`ue5\BveLightUE\Config\DefaultGame.ini` の `ProjectVersion` から取ります。2 つが違うと止まります。
- 設定ファイルの `[UE] Path` を `BveLightUE\BveLightUE.exe` にして、UTF-8（BOM 付き）で書きます。
- Visual C++ ランタイムのインストーラ 2 つが、エンジンのものと同じで、版が 14.50.35719.0 以上で、Microsoft の署名があることを確かめます。
- `README.md`、`LICENSE`、`docs` を写します。
- 描画アプリから、ログ（`Saved`）、デバッグ用のファイル（`*.pdb` など）、Direct3D と Vulkan のデバッグ層を外します。
- Unreal Engine に付属する部品のライセンス文（エンジンから）と、AMD のライセンス文（`licenses-extra`）を、`licenses` フォルダに写します。
- AMD FSR の DLL 2 つを、`d3d9.dll` の隣に写します。
- 配布物の設定ファイルで、開発用のキー（比較画像、景色の書き出し、1 コマの記録）が切ってある（0）ことを確かめます。元の設定ファイルでも `d3d9.dll` の既定でも切ってあり、違うと止まります。
- 最後に、NVIDIA DLSS の DLL と DLSS のプラグインがないこと、`Saved` と `*.pdb` がないこと、ビルドした PC のフォルダ名やユーザー名が入っていないことを確かめます。
- `-Build` を付けると、3.1（`build.ps1 -NoDeploy`）と 3.2（`package.ps1 -NoDLSS -Config <-Config の値>`）も続けて行います。

### 3.4 AMD FSR（任意）

FSR を使うには、AMD の FSR Unreal Engine プラグイン（UE-FSR 4.1.2、Unreal Engine 5.8 用）を自分で入れます。入れなくても、BveLightUE はそのままビルドして動きます。

1. AMD の FidelityFX SDK の Releases（https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK ）から、Unreal Engine 用の UE-FSR 4.1.2 の zip を取ります。
2. `tools\ue5\setup-fsr.ps1 -Zip <取った zip>` を実行します。zip の中の `FSR` フォルダを `ue5/BveLightUE/Plugins/FSR` に置き（このフォルダは Git で無視されます）、プラグインのフレーム補間モジュール（`FFXFrameInterpolation`）を `FSR.uplugin` から外します。
   - **この手順は省けません。** そのモジュールは、設定にかかわらずゲームのビューポートに割り込み、画面を持たない描画（`-RenderOffscreen`）の Unreal Engine 5.8 では、起動時に「Assertion failed: ViewportRHI」で描画アプリが止まります。フレーム生成は d3d9.dll がするので、このモジュールは使いません。
   - zip を手で展開して置いたときも、`tools\ue5\setup-fsr.ps1`（引数なし）を一度実行します。
3. `ue5/BveLightUE/BveLightUE.uproject` の `Plugins` に、`{"Name":"FSR","Enabled":true}` を足します（公開しているプロジェクトファイルには入っていません）。
4. `tools\ue5\package.ps1` で描画アプリをパッケージすると、FSR のプラグインも入ります。
5. d3d9.dll の FSR のフレーム生成には、AMD の `amd_fidelityfx_loader_dx12.dll` と `amd_fidelityfx_framegeneration_dx12.dll` が要ります（プラグインの `Binaries\Win64` にあります）。
   - 3.1 の `build.ps1` は、BVE のフォルダに配るとき（`-NoDeploy` なし）に、既定でそのフォルダから BVE のフォルダにコピーします（`src\BveLightUE\build` には写しません）。別の場所のものを使うときは、`-FfxDlls <フォルダ>` か環境変数 `BVELIGHTUE_FFX_DLLS` で指定します。
   - この 2 つがないと、FSR のフレーム生成は働かないだけで、ほかは動きます。
6. FSR のヘッダー 6 つ（MIT）は、このリポジトリの `src/BveLightUE/third_party/ffx` に入っています。d3d9.dll のビルドにはそれを使います。

- AMD の DLL は AMD の使用許諾に従います（[第三者ライセンス表記](THIRD_PARTY_NOTICES.md) の 2.3b）。リバースエンジニアリングは禁止です。
- `tools\make-dist.ps1` は、プラグインのある描画アプリから 2 つの DLL を d3d9.dll の隣に写し、AMD のライセンス文を `licenses` フォルダに入れます。プラグインがないと止まります。
- 設定は [操作説明書](USER_GUIDE.md) の `[UE] Fsr` と `[Render] FrameGenType` です。

## 4. 版を上げるとき

次の場所をそろえます。

- `src/BveLightUE/src/common.h` の `kProductVersion`
- `src/BveLightUESettings/Entry.cs` の `AssemblyVersion`、`AssemblyFileVersion`、`AssemblyInformationalVersion`
- `ue5/BveLightUE/Config/DefaultGame.ini` の `ProjectVersion`
- [変更履歴](CHANGELOG.md)
- 利用者向けの文書の版の表記（`README.md`、`docs` の `USER_GUIDE.md`、`BETA_NOTES.md`）

`tools/make-dist.ps1` が確かめるのは、`common.h` と `DefaultGame.ini` が同じことだけです。

## 5. 自作部分のライセンス

このリポジトリの作者が作ったコード、文書、アセット（`ue5/BveLightUE/Content/BVE/Materials` のマテリアル）は MIT ライセンスです（[LICENSE](../LICENSE)）。
Unreal Engine、NVIDIA DLSS、Streamline、AMD FSR、BVE Trainsim など、作者が作っていないものは対象外です。

## 関連文書

- [README](../README.md)
- [第三者ライセンス表記](THIRD_PARTY_NOTICES.md)
- [利用許諾](EULA.md)

---

© 2026 KEIO8000
