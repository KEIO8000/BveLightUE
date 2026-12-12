# 利用許諾（EULA）

ベータ版のため、この利用許諾の内容は予告なく変更されることがあります。変更後は、新しい版をこのリポジトリで公開した時点から適用します。

対象: BveLightUE（「BVE Trainsim 6 用 Unreal Engine 描画アドオン（仮）」）0.1.0-beta 以降の配布物（以下「本ソフトウェア」）
作者: KEIO8000（以下「作者」）
著作権: Copyright © 2026 KEIO8000（作者が書いたコードと文書）

本ソフトウェアを使った時点で、この利用許諾に同意したものとします。同意できない場合は使わないでください。

## 1. 本ソフトウェアの構成とライセンス

| 部分 | ファイル | ライセンス |
|---|---|---|
| 自作部分 | d3d9.dll、BveLightUESettings.dll、bvelightue.ini、bvelightue-rules.ini、文書 | MIT ライセンス（[LICENSE](../LICENSE)） |
| 描画アプリ | BveLightUE フォルダ（BveLightUE.exe など） | 自作のコードは MIT ライセンス。中に含まれる Unreal Engine は Epic Games, Inc. のライセンス技術で、この利用許諾と下の第 3 条に従います。 |
| 第三者の部品 | Unreal Engine に付属する部品 | 各部品のライセンス（[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)） |
| AMD FSR（任意） | 描画アプリに入っている AMD FSR の Unreal Engine プラグイン、d3d9.dll の隣の `amd_fidelityfx_loader_dx12.dll`、`amd_fidelityfx_framegeneration_dx12.dll`（配布物に含まれます） | AMD のライセンス（プラグインは MIT、DLL は AMD FidelityFX SDK のバイナリ用ライセンス。下の第 5 条、文は `licenses` フォルダ） |
| Microsoft Visual C++ ランタイムのインストーラ | 描画アプリの中の `BveLightUE\Engine\Extras\Redist\en-us\vc_redist.x64.exe`、`vc_redist.arm64.exe`（配布物に含まれます） | Microsoft Corporation の使用許諾（インストーラが表示します。下の第 6 条） |
| NVIDIA DLSS（任意、配布物には含まれません） | 利用者が設定画面で入れる BveLightUE-DLSS フォルダ | NVIDIA Corporation のライセンス（下の第 4 条） |

## 2. 利用の許可

1. 本ソフトウェアは無料で使えます。
2. 個人・団体を問わず、BVE Trainsim 6 と組み合わせて使うことができます。
3. 自作部分は、MIT ライセンスの条件で、改変・再配布ができます。
4. 配布物をそのまま再配布するときは、この利用許諾と同梱の文書を一緒に配ってください。

## 3. Unreal Engine についての条件

1. 本ソフトウェアには、Epic Games, Inc. の Unreal Engine（以下「ライセンス技術」）が含まれます。
2. **作者および Epic Games, Inc. は、ライセンス技術について、明示・黙示を問わず、いかなる表明・保証・条件も行わず、ライセンス技術に関するいかなる責任も負いません。**
3. 利用者は、本ソフトウェアに含まれるライセンス技術を取り出して、自分の製品・サービス・プロジェクトに組み込んではいけません。

English (required notice):
The Software includes Unreal® Engine, licensed technology of Epic Games, Inc. ("Licensed Technology"). The author and Epic Games, Inc. disclaim any and all representations, warranties, conditions and liabilities, express or implied, related to the Licensed Technology. You may not incorporate any Licensed Technology into your own products, services or other projects.

## 4. NVIDIA DLSS についての条件

1. NVIDIA DLSS（超解像とフレーム生成）は NVIDIA Corporation のソフトウェアで、本ソフトウェアの配布物には含まれていません。
2. 設定画面の「NVIDIA DLSS を入れる」の機能は、利用者の操作で、NVIDIA が GitHub で公開している配布物から NVIDIA のファイルを利用者の PC に直接ダウンロードします。作者は NVIDIA のファイルを配布しません。
3. NVIDIA のファイルを入れるには、表示される NVIDIA のライセンスに利用者が同意する必要があります。この同意は利用者と NVIDIA の間の契約で、NVIDIA のファイルの利用はそのライセンスに従います。
4. 作者は、NVIDIA のファイルとその動作について、何も保証しません。NVIDIA の配布物の変更や配布の停止により、この機能が使えなくなることがあります。
5. NVIDIA DLSS を入れなくても、本ソフトウェアは使えます。

## 5. AMD FSR についての条件

1. 本ソフトウェアには、AMD FSR（超解像とフレーム生成）のための、Advanced Micro Devices, Inc.（AMD）のソフトウェアが含まれます。描画アプリの FSR プラグインと、AMD FidelityFX の DLL です。
2. これらは AMD のソフトウェアで、AMD のライセンスに従って配布物に含めています。ライセンスの文は、配布物の `licenses` フォルダの `AMD_FidelityFX_SDK_binary_license.txt`（DLL）と `AMD_FSR_Unreal_plugin_LICENSE.txt`（プラグイン）にあります。AMD のファイルの利用は、これらのライセンスに従います。
3. AMD の DLL は、AMD のライセンスにより、リバースエンジニアリング、逆コンパイル、逆アセンブルが禁止されています。
4. 作者は、AMD のファイルとその動作について、何も保証しません。
5. AMD FSR は任意の機能です。使わなくても（設定でオフのままでも）、本ソフトウェアは使えます。

## 6. Microsoft Visual C++ ランタイムのインストーラについての条件

1. 本ソフトウェアには、描画アプリを動かすために必要な Microsoft Visual C++ 再頒布可能パッケージのインストーラ（Microsoft Corporation のソフトウェア）が、変更を加えずに含まれています。
2. このインストーラと、それが入れるランタイムの利用は、インストーラが表示する Microsoft の使用許諾に従います。
3. 利用者は、このインストーラを本ソフトウェアのための導入にだけ使い、取り出して別に配ったり、変更したりしてはいけません。
4. 作者は、Microsoft のソフトウェアとその動作について、何も保証しません。

## 7. 禁止事項

1. 本ソフトウェアを、法令や公序良俗に反する目的に使うこと。
2. 本ソフトウェアを、作者・BVE Trainsim の作者・Epic Games, Inc.・その他の第三者が公認または提供しているかのように示すこと。
3. 本ソフトウェアで表示した路線・車両のデータを、そのデータの作者の規約に反して使うこと（下の第 9 条）。

## 8. 非公式のソフトウェアであること

1. 本ソフトウェアは、BVE Trainsim の作者（mackoy 氏）とは関係のない、非公式のソフトウェアです。
2. 本ソフトウェアについて、BVE Trainsim の作者や路線・車両の作者に問い合わせないでください。
3. 問い合わせは、GitHub の Issues（https://github.com/KEIO8000/BveLightUE/issues）にお願いします。
4. Epic Games, Inc.、NVIDIA Corporation、Advanced Micro Devices, Inc.、Microsoft Corporation とも、提携・後援の関係はありません。

## 9. 路線・車両のデータについて

1. 本ソフトウェアは、利用者が持っている BVE の路線・車両のデータを読み取って描き直します。データそのものは配布しません。
2. 路線・車両のデータの権利は、それぞれの作者にあります。
3. 本ソフトウェアで描いた画面の画像や動画を公開するときは、データの作者の規約に従ってください。

## 10. 保証の否認と責任の制限

1. 本ソフトウェアは「現状のまま」提供します。動作、正確さ、特定の目的への適合性などについて、作者はいかなる保証もしません。
2. 本ソフトウェアはベータ版です。不具合が残っていること、機能や設定が予告なく変わること、配布が予告なく中止されることがあります。
3. 本ソフトウェアの使用や使用できなかったことにより生じたいかなる損害（データの消失、PC の不具合、BVE の動作不良などを含む）についても、作者は責任を負いません。
4. 本ソフトウェアは BVE のファイルを書き換えませんが、使用前に大切なデータのバックアップを取ることをお勧めします。

## 11. 配布の停止

作者は、権利者からの求めなどにより、本ソフトウェアの配布を予告なく停止することがあります。

## 関連文書

- [README](../README.md)
- [第三者ライセンス表記](THIRD_PARTY_NOTICES.md)
- [クレジット・商標表記](CREDITS.md)
- [データの扱い](DATA_HANDLING.md)
