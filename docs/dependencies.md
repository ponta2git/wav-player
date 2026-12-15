# 依存とライセンス

公開するのは WAV Player の自作ソース一式。SDK は各自で取得し、実行ファイルはローカルでビルドする。

## 開発環境

[必要な環境](../README.md#必要な環境)と[インストール構成](../.vsconfig)を参照。ビルド PC には Visual Studio 2026 安定版（MSVC v145）、Windows SDK 10.0.26100.0、ASIO SDK 2.3.4 を用意する。再生 PC に必要なのは対象 OS と CPU、機器の x64 ASIO ドライバー。

## ASIO SDKの取得

| [Steinberg 配布元](https://www.steinberg.net/developers/asiosdk-open/)の ZIP | バイト数 | SHA-256 |
|---|---:|---|
| [ASIO-SDK_2.3.4_2025-10-15.zip](https://download.steinberg.net/sdk_downloads/ASIO-SDK_2.3.4_2025-10-15.zip) | 8,910,208 | `D5EBF0C20DD2C5F43771FD0C1418F4B361BF52434EE670097CFA6B3A335E2ECA` |

- **自動取得**　リポジトリ直下で `build.cmd -FetchSdk` を実行する。[取得スクリプト](../scripts/fetch-asio-sdk.ps1)がハッシュを照合し、`external/asiosdk/` に展開する。既存の展開先は上書きしない。配置済みなら [`build.cmd`](../README.md#ビルド) を使う。
- **手動配置**　同じ ZIP のハッシュを照合し、`ASIOSDK/` の中身をコピーする。`external/asiosdk/common/iasiodrv.h` があることを確認する。
- **更新**　ZIP と展開先は Git 管理外とし、取得スクリプト・CI・上表の版とハッシュを同時に更新する。

## ライセンスの範囲

| 対象 | 適用する条件 |
|---|---|
| 自作のソースコード・スクリプト・文書・設定・ビルド定義 | [GNU GPL version 3 only](../LICENSE)（`GPL-3.0-only`） |
| ASIO SDK | GPLv3 を選択。`LICENSE.txt`、`common/LICENSE.txt`、各ファイルの個別表記を確認し、著作権・ライセンス・免責表示を保持する。ASIO は Steinberg の商標で、製品名は WAV Player とする |
| Visual Studio、Windows SDK、Microsoft のランタイム、機器ドライバー | 各権利者の条件と、MSVC 標準ライブラリのヘッダーなどの個別のライセンス表記に従う |

## ソース公開とローカルビルド

`out/player/` はビルド PC から再生 PC へのコピー用。リポジトリや GitHub Release に SDK・CRT・実行ファイル・再生用フォルダーの ZIP を含めない。[CI](test-specification.md#ローカルとciの全検証) も実行物を配布せず、詳細ログはランナー内に置く。

## バイナリを再配布する場合

Releaseは `/MT` で標準CRTを静的リンクする。EXEにはランタイム由来のコードが含まれるため、ソースの公開だけで個別のEXEの再配布許諾が確定するわけではない。バイナリを配布する場合は次の条件を分けて確認する。

1. **対応ソースの範囲。** アプリのソース、ビルドスクリプト、使用したASIO SDKヘッダーなど、配布するバイナリに対応するソースを特定する。System Libraryや汎用ビルドツールとして除外できるかは構成物ごとに判断する。[GPLv3 第1条](https://www.gnu.org/licenses/gpl-3.0.en.html#section1)
2. **ネットワークで提供する場所。** GPLv3第6条(d)の方法では、バイナリの配布場所から、対応ソースも追加料金なく同等の手段で入手できるようにする。別のサーバーを使う場合も、正確な版の入手先をバイナリに併記し、配布者が必要な期間の入手可能性を確保する。[GPLv3 第6条](https://www.gnu.org/licenses/gpl-3.0.en.html#section6)
3. **Microsoftの再配布条件。** 静的ランタイムの許諾はGPLのSystem Library例外とは別に、適用されるライセンス、再配布対象リスト、必要な表示・同意条件を確認する。自作部分についてGPLが与える再配布の権利は維持する。[Microsoftの再配布条件の確認方法](https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files)
