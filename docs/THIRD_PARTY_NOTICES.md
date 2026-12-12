# 第三者ライセンス表記

ベータ版のため、この文書の内容は予告なく変更されることがあります。

BveLightUE の配布物には、作者が作っていないソフトウェアが含まれます。それぞれの権利は各権利者にあり、各ライセンスに従います。
作者が作ったコード、文書、アセット（描画アプリのマテリアル）だけが MIT ライセンス（[LICENSE](../LICENSE)）の対象です。

## 1. ソースコード（このリポジトリ）に含まれるもの

このリポジトリに含まれる第三者のソフトウェアは、次のとおりです。

| もの | 場所 | 権利者 | ライセンス |
|---|---|---|---|
| NVIDIA Streamline SDK 2.14.16 のヘッダー | `ue5/BveLightUE/Plugins/BveDLSS/Source/ThirdParty/Streamline/`（ライセンスの文は同じ場所の `license.txt`） | NVIDIA Corporation | MIT License（下の 2.3） |
| 上のうち `include/sl_security.h` の署名確認の部分 | 同上 | Microsoft Corporation（NVIDIA のヘッダーが Microsoft のサンプル「Example C Program: Verifying the Signature of a PE File」を元にしています） | MIT License（下の 2.3a） |
| AMD FSR API のヘッダー 6 つ（AMD FidelityFX SDK 2.4.0 のもの。変えていません） | `src/BveLightUE/third_party/ffx/`（ライセンスの文は同じ場所の `LICENSE.txt`） | Advanced Micro Devices, Inc. | MIT License |

- Streamline のヘッダーのうち、BveLightUE が使わない `sl_matrix_helpers.h`（行列の計算の見本）は入れていません。

ビルドに必要な次のものは、各自で入手してください（[BUILDING.md](BUILDING.md)）。

| もの | 入手先 | ライセンス |
|---|---|---|
| Unreal Engine 5.8 | Epic Games Launcher など | Unreal Engine EULA（https://www.unrealengine.com/eula/unreal） |
| NVIDIA Streamline SDK（ヘッダーだけ使う） | https://github.com/NVIDIA-RTX/Streamline | MIT 系のライセンス（下の 2.3） |
| AMD FSR Unreal Engine プラグイン 4.1.2（任意。描画アプリを FSR 付きでビルドするときだけ） | https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK の Releases（GPUOpen） | MIT License（プラグインの部分。AMD の DLL は下の 2.3b） |
| Visual Studio の C++ ツール、Windows SDK | Microsoft | 各製品の使用許諾 |
| .NET Framework の C# コンパイラー | Windows に付属 | Microsoft の使用許諾 |

## 2. 配布物（GitHub の Releases の zip）に含まれるもの

### 2.1 Unreal Engine

- BveLightUE フォルダの描画アプリには、Epic Games, Inc. の Unreal® Engine が含まれます。
- Unreal® Engine, Copyright 1998 – 2026, Epic Games, Inc. All rights reserved.
- Unreal Engine の部分は、Unreal Engine EULA に従って配布しています。利用者に対する条件は [EULA.md](EULA.md) の第 3 条です。
- Unreal Engine が出力する表記は、配布物の `BveLightUE\NOTICES.txt` にあります。

### 2.2 Unreal Engine に付属する部品

次の部品は、Unreal Engine 5.8 の配布物に含まれ、パッケージしたアプリと一緒に置かれるものです。
ライセンス文は、配布物の `licenses` フォルダに入れています（Unreal Engine 5.8 の Engine/Source/ThirdParty/Licenses から写したもの）。

| ファイル | 部品 | 権利者 | ライセンス |
|---|---|---|---|
| D3D12Core.dll | DirectX 12 Agility SDK | Microsoft Corporation | Agility SDK のライセンス |
| DirectML.dll | DirectML | Microsoft Corporation | DirectML のライセンス |
| dbghelp.dll、xaudio2_9redist.dll | Windows の再配布用部品 | Microsoft Corporation | 各部品の再配布条件（Unreal Engine に同梱） |
| tbb12.dll、tbbmalloc.dll | oneTBB | Intel Corporation ほか | Apache License 2.0 |
| msquic.dll | MsQuic | Microsoft Corporation | MIT License |
| onnxruntime.dll | ONNX Runtime | Microsoft Corporation | MIT License |
| libogg_64.dll、libvorbis_64.dll、libvorbisfile_64.dll | Ogg / Vorbis | Xiph.Org Foundation | BSD 系のライセンス |
| GFSDK_Aftermath_Lib.x64.dll | NVIDIA Nsight Aftermath（Unreal Engine のクラッシュ診断用の部品） | NVIDIA Corporation | NVIDIA Aftermath SDK のライセンス（Unreal Engine に同梱） |
| エンジンのフォント処理 | FreeType | The FreeType Project | FreeType License（Portions of this software are copyright © The FreeType Project (www.freetype.org). All rights reserved.） |

### 2.3 NVIDIA Streamline のヘッダー（d3d9.dll と描画アプリ）

d3d9.dll（フレーム生成）と描画アプリの BveDLSS プラグイン（DLSS の拡大）は、NVIDIA Streamline SDK のヘッダーを使ってビルドしています（ヘッダーの一部のコードがそれぞれに入ります）。Streamline と DLSS の DLL そのものは配布物に含まれません。利用者が NVIDIA DLSS を入れたときだけ、それを読み込んで使います（2.4）。

各ヘッダーの著作権表記の年は、ヘッダーによって 2022-2023、2022-2024、2022-2025、2023、2024 のいずれかです。

```
Copyright (c) 2022-2025 NVIDIA CORPORATION. All rights reserved

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

### 2.3a sl_security.h の元になった Microsoft のサンプル

`sl_security.h` の、PE ファイルの署名を確かめる部分は、Microsoft のドキュメントのサンプルコード（https://learn.microsoft.com/en-us/windows/win32/seccrypto/example-c-program--verifying-the-signature-of-a-pe-file ）を元にしています。Microsoft のドキュメントのサンプルコードは MIT License で提供されています（https://github.com/MicrosoftDocs/win32/blob/docs/LICENSE-CODE ）。

```
Copyright (c) Microsoft Corporation.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

### 2.3b AMD FSR（描画アプリのプラグインと AMD の DLL）

FSR（AMD FidelityFX Super Resolution）の拡大とフレーム生成のために、配布物に AMD のものが次のとおり入っています。

| もの | 場所 | 権利者 | ライセンス |
|---|---|---|---|
| AMD FSR Unreal Engine プラグイン 4.1.2（描画アプリに組み込み済み） | `BveLightUE\BveLightUE\Plugins\FSR` | Advanced Micro Devices, Inc. | MIT License（ライセンスの文は `licenses\AMD_FSR_Unreal_plugin_LICENSE.txt`） |
| amd_fidelityfx_loader_dx12.dll、amd_fidelityfx_framegeneration_dx12.dll（`d3d9.dll` と同じフォルダ） | 同左 | Advanced Micro Devices, Inc. | AMD FidelityFX SDK のバイナリのライセンス（下の文。全文は `licenses\AMD_FidelityFX_SDK_binary_license.txt`） |
| amd_fidelityfx_loader_dx12.dll、amd_fidelityfx_framegeneration_dx12.dll、amd_fidelityfx_upscaler_dx12.dll（`BveLightUE\BveLightUE\Plugins\FSR\Binaries\Win64`） | 同左 | Advanced Micro Devices, Inc. | 同上 |

- 上の DLL は AMD FidelityFX SDK 2.4.0 のものです。BveLightUE のソースには、この DLL のコードは入っていません（ヘッダーだけ。1 を参照）。
- このライセンスにより、これらの DLL のリバースエンジニアリング、逆コンパイル、逆アセンブルは禁止されています。
- AMD、FSR、FidelityFX は、Advanced Micro Devices, Inc. の商標です。
- 次の文は、ライセンスが再配布のときに載せるよう求めているものです（原文のまま）。

```
The following license applies to all files except as noted below.

Copyright (C) Advanced Micro Devices, Inc.

REDISTRIBUTION: Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the “Software”), to install, reproduce, copy and distribute copies of the Software, in binary form only, and to permit persons to whom the Software is provided to do the same, provided that the following conditions are met:

No reverse engineering, decompilation, or disassembly of this Software is permitted.

Redistributions must reproduce the above copyright notice, this permission notice, and the following disclaimers and notices in the Software documentation and/or other materials provided with the Software.

DISCLAIMER: THE USE OF THE SOFTWARE IS AT YOUR SOLE RISK.  THE SOFTWARE IS PROVIDED “AS IS” AND WITHOUT WARRANTY OF ANY KIND AND COPYRIGHT HOLDER AND ITS LICENSORS EXPRESSLY DISCLAIM ALL WARRANTIES, EXPRESS AND IMPLIED, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT. COPYRIGHT HOLDER AND ITS LICENSORS DO NOT WARRANT THAT THE SOFTWARE WILL MEET YOUR REQUIREMENTS, OR THAT THE OPERATION OF THE SOFTWARE WILL BE UNINTERRUPTED OR ERROR-FREE.  THE ENTIRE RISK ASSOCIATED WITH THE USE OF THE SOFTWARE IS ASSUMED BY YOU.  FURTHERMORE, COPYRIGHT HOLDER AND ITS LICENSORS DO NOT WARRANT OR MAKE ANY REPRESENTATIONS REGARDING THE USE OR THE RESULTS OF THE USE OF THE SOFTWARE IN TERMS OF ITS CORRECTNESS, ACCURACY, RELIABILITY, CURRENTNESS, OR OTHERWISE.

DISCLAIMER: UNDER NO CIRCUMSTANCES INCLUDING NEGLIGENCE, SHALL COPYRIGHT HOLDER AND ITS LICENSORS OR ITS DIRECTORS, OFFICERS, EMPLOYEES OR AGENTS (“AUTHORIZED REPRESENTATIVES”) BE LIABLE FOR ANY INCIDENTAL, INDIRECT, SPECIAL OR CONSEQUENTIAL DAMAGES (INCLUDING DAMAGES FOR LOSS OF BUSINESS PROFITS, BUSINESS INTERRUPTION, LOSS OF BUSINESS INFORMATION, AND THE LIKE) ARISING OUT OF THE USE, MISUSE OR INABILITY TO USE THE SOFTWARE, BREACH OR DEFAULT, INCLUDING THOSE ARISING FROM INFRINGEMENT OR ALLEGED INFRINGEMENT OF ANY PATENT, TRADEMARK, COPYRIGHT OR OTHER INTELLECTUAL PROPERTY RIGHT EVEN IF COPYRIGHT HOLDER AND ITS AUTHORIZED REPRESENTATIVES HAS BEEN ADVISED OF THE POSSIBILITY OF SUCH DAMAGES.  IN NO EVENT SHALL COPYRIGHT HOLDER OR ITS AUTHORIZED REPRESENTATIVES TOTAL LIABILITY FOR ALL DAMAGES, LOSSES, AND CAUSES OF ACTION (WHETHER IN CONTRACT, TORT (INCLUDING NEGLIGENCE) OR OTHERWISE) EXCEED THE AMOUNT OF US$10.
```

### 2.3c Microsoft Visual C++ 再頒布可能パッケージのインストーラ

描画アプリを動かすのに要る Visual C++ ランタイムのインストーラが、描画アプリのフォルダに入っています（Unreal Engine 5.8 に付いているものを、そのまま入れています）。

| ファイル | 場所 | 版 | 権利者 | ライセンス |
|---|---|---|---|---|
| vc_redist.x64.exe | `BveLightUE\Engine\Extras\Redist\en-us` | 14.50.35719.0 | Microsoft Corporation | Microsoft の使用許諾（Microsoft Visual C++ V14 Redistributable and Runtime。インストーラを実行すると表示されます） |
| vc_redist.arm64.exe（ARM 版 Windows 用） | 同上 | 14.50.35719.0 | Microsoft Corporation | 同上 |

- 作者は、Visual Studio の使用許諾の「Distributable Code」の条件に従って、変更を加えずに配布しています。
- 使い方は [操作説明書](USER_GUIDE.md) 3 章、利用者に対する条件は [EULA.md](EULA.md) の第 6 条です。
- Microsoft、Visual C++、Visual Studio は、Microsoft Corporation の商標です。

### 2.4 含まれないもの

- NVIDIA DLSS と、NVIDIA Streamline の DLL は含まれません（NVIDIA のもので含まれるのは、2.2 の Unreal Engine に付属する GFSDK_Aftermath_Lib.x64.dll だけです）。
  - 利用者は、設定画面の「NVIDIA DLSS を入れる」で、NVIDIA の配布物（NVIDIA Streamline SDK 2.14.16、https://github.com/NVIDIA-RTX/Streamline ）から自分で入れられます。
  - そのファイルは NVIDIA のライセンス（NVIDIA RTX SDKs、NVIDIA Reflex、Streamline の MIT）に従います。ライセンスの文は、入れるときに表示され、入れたフォルダ（`BveLightUE-DLSS`）にも保存されます。
- AMD FSR の DLL は 2.3b のとおり含まれます。FSR のソース（AMD FidelityFX SDK のうち、ヘッダー 6 つ以外）は含まれません。
- BVE Trainsim 本体、SlimDX、路線・車両のデータは含まれません。

## 3. BveLightUE の自作部分

- d3d9.dll、BveLightUESettings.dll、設定ファイル、文書、描画アプリのうち作者が書いたコード。
- 描画アプリのマテリアルとマテリアル パラメーター コレクション（`ue5/BveLightUE/Content/BVE/Materials`、`tools/ue5/create_materials.py` と `tools/ue5/create_rain.py` で作成）。マテリアルが参照するエンジンのアセット（`/Engine/...`）は Unreal Engine の一部で、対象外です。
- Copyright (c) 2026 KEIO8000
- MIT License（[LICENSE](../LICENSE)）

## 関連文書

- [README](../README.md)
- [利用許諾](EULA.md)
- [クレジット・商標表記](CREDITS.md)

---

© 2026 KEIO8000（BveLightUE の文書。第三者の部品の権利は、それぞれの権利者にあります）
