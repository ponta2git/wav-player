# ビルド設定・成果物とソースの監査

Windows x64 の[全検証](test-specification.md#ローカルとciの全検証)では、ソース・ビルド設定・成果物の監査と[監査の自己検査](#監査の自己検査)を毎回行う。**手動の否定例**は監査規則の変更時に、ソースの複製や別ビルドで1つずつ試す。

## ソース登録とビルド設定

### 公開対象とプロジェクト構成

[コミット前の確認](development.md#コミット前の確認)では `scripts/check-public-source.ps1 -Tracked` で[公開対象一覧](../build/public-files.txt)と Git の追跡ファイルを大文字・小文字まで照合する。重複・欠落・生成物・ローカル専用パス・再解析ポイント・機器を選択済みの設定を拒否する。

`scripts/check-project-layout.ps1` はビルドせずに次を照合する。

| 対象 | 合格条件 |
|---|---|
| 共有ライブラリと製品・試験の両 EXE | 共有ソース一覧はライブラリだけが1回読み込み、両 EXE は共有オブジェクトを参照する。専用ソースを含め登録漏れ・重複がなく、Solution Items に漏れ・実体のない項目がない |
| 層と SDK | 直接の include が[層と依存の向き](architecture.md#層と依存の向き)に従い、他層の内部ヘッダーを使わない。`playback`・`control` の公開範囲と SDK 境界を守り、`ui`・`main.cpp`・`playback_controller.h` から SDK に推移的にも到達しない |
| 試験 | 下位層の試験群は再生・制御・GUI に直接依存しない。試験ファイルと `suites.h` の表が一対一で対応する |
| `src` の文字列整形 | `<format>`・`<print>`・iostream・文字列ストリーム・`<iomanip>`・`<locale>` の include、`std::format` 系・`std::print`・`std::to_chars` を拒否し、ファイルと行を示す。`//` コメントと `std::from_chars` 用の `<charconv>` は許す |
| `README.md` と `docs/*.md` | 相対リンクのファイルと指定した見出しが存在する。外部リンクは対象外。見出しは小文字にし、文字・数字・`_`・`-`・空白だけを残して空白を `-` に置き換える。重複には `-1`・`-2` と順に付ける |

CI の `scripts/tests/project-layout.tests.ps1` は公開対象の複製で各違反を1つずつ試し、理由まで照合する。整形は `#include <format>`・`<sstream>` と `std::to_chars`・`std::format` の呼び出し、リンクは見出しの改名・存在しないファイルや断片を試す。コメントだけの言及と外部リンクは合格。

### コンパイル設定

[Directory.Build.props](../Directory.Build.props) が指定する MSVC `14.52.37025` と Windows SDK を3プロジェクトで共用する。固定版の不在・別版の選択、`cl.exe`・`link.exe`・`dumpbin.exe`・ASan 構成で必要なランタイムの欠落はコンパイル前に失敗とする。

`scripts/verification/build-settings.ps1` は `MSBuild /getItem:ClCompile` で全構成の翻訳単位を評価し、違反した単位と値を示す。

| 構成 | CRT | `EnableASAN` | 全体最適化 |
|---|---|---|---|
| Debug | `/MTd` | 無効 | 無効 |
| Debug-ASan | `/MTd` | 全単位で有効 | 無効 |
| Release | `/MT` | 無効 | 起動ガード以外で有効 |

- 全構成で `LanguageStandard=stdcpp23`。`AdditionalOptions` は `/utf-8 /Zc:__cplusplus /arch:AVX2 /Zc:throwingNew /Zc:preprocessor /Brepro` の順に各1つ。起動ガードの `src/app/startup.cpp` と `src/wavplay/core/cpu_features.cpp` だけは同じ位置に `/arch:SSE4.2` を使う。
- `cl` は競合時に最後の指定を採る。項目設定の後に渡る `AdditionalOptions` の重複や追加（`/arch:AVX512`・`/Od`・`/GL-`・`-std:c++latest`・`/Zc:preprocessor-` など）を拒否する。
- Release の製品コードは `src/wavplay/ui`・`settings`・`playlist` 以下を `MinSpace`、ほかを `MaxSpeed` とする。

全検証では `planar_conversion` 群のコンパイル時にも次を確かめる。

- `_MSVC_LANG==202302L`、`_HAS_CXX26==0`、`__cplusplus==_MSVC_LANG`、`_MSVC_TRADITIONAL==0`。
- `_WIN32_WINNT` と `WINVER` は `_WIN32_WINNT_WIN10`、`TCHAR` は `wchar_t` と同じ大きさ。`NTDDI_VERSION==NTDDI_WIN11_GE` は SDK 10.0.26100 の既定値でも成立し、`NTDDI_VERSION` の固定解除は検出できない。

**手動の否定例**　`build/Common.props`・`build/WavplaySources.props`・試験プロジェクトの設定を1か所ずつ変える。

## マニフェスト・版情報・ReleaseのPE

`scripts/verification/release-image.ps1` は全構成の `wavplay.exe` と `wavplay_tests.exe` からマニフェスト（resource #1）を抽出し、次の各項目が1件ずつあることを確かめる。

- `Wavplay.WindowsHost` の `assemblyIdentity`、Common Controls v6、Windows 10/11 互換
- `PerMonitorV2`、`longPathAware`、`asInvoker` と `uiAccess=false`

以下は **Release の `wavplay.exe`** を対象とする。版は埋め込み情報、PE は `dumpbin /headers`、取り込みモジュールは `dumpbin /dependents` から判定する。エクスプローラーの表示やインライン展開に依存しない。

| 項目 | 合格条件 | 手動の否定例 |
|---|---|---|
| 版情報 | 製品名・説明は `WAV Player`。ファイル・製品の版は文字列と固定値ともマニフェストの版と一致 | `build/app.manifest` の版だけを 1.0.0.1 に変更。VERSIONINFO のない `wavplay_tests.exe` も試す |
| PE と[緩和策](architecture.md#命令セットの前提) | x64 の Windows GUI。`DllCharacteristics` の GUARD_CF（0x4000）と `CET compatible` の表示がない | `out\` 以外に `/guard:cf`・`/CETCOMPAT` 付きでビルド |
| [スワップからの実行](architecture.md#メモリ配置) | ファイルヘッダーに `/SWAPRUN:CD,NET` の両フラグ（リムーバブル媒体 0x400、ネットワーク 0x800）がある | 複製の特性を 0x22・0x422・0x822 に変更 |
| 取り込み DLL | 通常・遅延読み込みの名前が大小文字を除いて許可リストと完全に一致する。動的 CRT は許可外。過不足は名前で示す | `out\` 以外に WINMM（通常・遅延）や WINSPOOL.DRV（`.dll` 以外、通常）を追加してビルド。許可リストの追加・削除も試す |
| デバッグディレクトリ | `coffgrp` の `(LTCG)`、`repro`、`cv` が各1件。`cv` はパスなしの `wavplay.pdb` を示す | リンクの `/Brepro /PDBALTPATH:%_PDB%` または `/GL`・`/LTCG` を除いてビルド |

緩和策・スワップの違反では該当する設計、デバッグディレクトリの違反では `build/Common.props` のスイッチを示す。`wWinMain` による `core::lock_process_image` の呼び出しは製品の照会で別途確認する。

`scripts/verify.ps1` は MSVC（`VCToolsInstallDir` の版）・Windows SDK の版と、Release の両 EXE の SHA-256 を表示する。ハッシュは成果物の識別に使い、ツールセットの違いで変わり得るため一致を求めない。

## コールバックと起動時の生成コード

`scripts/verification/` の `startup-code.ps1` と `realtime-code.ps1` は、Release の `wavplay.exe` と隣の PDB から得た `dumpbin /disasm:nobytes` を共用する。起動ガード以外は LTCG で `.obj` が中間表現のため、生成コードは最終 EXE の逆アセンブルかリンク時の `/FAcs` 一覧で確認する。[最適化の方針](architecture.md#最適化の方針)

### 起動とアドレスの照合

[命令セットの前提](architecture.md#命令セットの前提)に従い、起動ガード・製品側の CRT/TLS 初期化・CPU 要件を満たさない場合の終了処理を SSE4.2 の範囲に限る。ガード通過後のコールバックでは整数 AVX2/BMI、LZCNT・MOVBE などを以下の制約内で許す。

宛先が `シンボル名 (RVA)` の場合、RVA にイメージベースを加え、関数入口のアドレスと名前を照合する。起動時に `atexit` に登録するデストラクターは絶対アドレス表記も読み、リンクマップで到達経路を確かめる。

### コールバックと補充

関数名は大小文字を区別する。各入口から製品関数への直接呼び出しとジャンプを推移的にたどる。

| 経路 | 入口と追跡範囲 | 判定 |
|---|---|---|
| コールバック | コールバック表の `switch_buffer`・`sample_rate_changed`・`asio_message`。`switch_buffer` 配下の `is_streaming` も独立した関数として残れば入口に加える | 下記の命令幅・呼び出し先・命令・分岐の全規則 |
| 定常補充 | `PrefetchRing::Impl::fill_slots` と `wavplay::audio` の無名名前空間の全関数。間接呼び出しの変換カーネルは名前で探す。曲境界の `GaplessRun::advance_track` の手前で止める | 命令幅の規則だけを適用。取り込み関数・CRT・例外送出は許す。`fill_slots` がないか、カーネルが1つもなければ失敗 |

**共通の命令幅**　YMM レジスターまたは `ymmword` を使う命令と、オペランドのない `vzeroupper`・`vzeroall` を拒否する。

**コールバック固有の規則**

- 製品関数はインライン展開の形を問わない。ただしサイズ優先の `wavplay::ui`・`wavplay::settings`・`wavplay::playlist` に到達すれば、装飾名・非装飾名とも該当関数を示して失敗する。
- 取り込み関数は `SetEvent` だけを許す。間接呼び出し、CRT の `memcpy`・`memset` を含む製品外の関数、`__chkstk`・GS クッキー・`__guard_*`・`_CxxThrowException`・`operator new/delete` は拒否する。
- 浮動小数点の算術・変換・比較（VEX を含む）、許可した整数・移動命令以外の VEX、AVX512/EVEX、zmm・マスクレジスターのオペランド、マスク命令 `k*` を拒否する。CRT の CPU 判定値 `__isa_available`・`__isa_enabled`・`__isa_inverted`・`__favor` の読み取りも拒否する。
- 間接ジャンプは製品関数内で次の4命令が連続する MSVC の switch だけを許し、検出時に表示する。R は E の64ビット版で B と異なる。表はイメージベース＋D にあり、`jmp` より後ろの同じ関数内に限る。表以降は命令として読まない。`lea` の巻き上げなどで連続しなければ失敗する。

```text
lea B,[イメージベース]
mov E,dword ptr [B+I*4+D]
add R,B
jmp R
```

違反や `int 3` の詰め物以外の解読不能行は関数と命令を、ラベル欠落は PDB を、入口欠落は関数名を示して失敗する。

**参考値**　コールバックでは製品関数・命令・ロック付き命令の数、取り込み関数の呼び出し、4 KiB のコードページを表示する。補充の準備と曲境界（`PrefetchRing::Impl::produce` と `GaplessRun::advance_track`）は関数ごとに YMM 命令と `vzeroupper` の件数を示す。

### CRT の表明・出力・ブロック関数

同じ逆アセンブルの名前で判定し、インライン展開の形は問わない。

| 対象 | 拒否するもの |
|---|---|
| 製品の表明 | `_wassert` のラベル・呼び出し先。標準の `assert` は Debug だけで評価し、`build/Common.props` で Release だけに定義する `NDEBUG` を製品で取り消さない |
| CRT の stdio 出力 | `fputs`・`fwrite`・`fputc`・`puts`・`__stdio_common_vf(w)printf` 系などがラベルか操作対象に現れる。終了処理の `_fflush_nolock` などは対象外 |
| 変換 | `wavplay::audio` から `memcpy`・`memmove`・`memset` への直接の `call`・`jmp`。関数自身の名前空間で判定し、引数の型は除く。違反時は関数と命令、対象関数がないときは PDB を示す |

### 生成コードに対する手動の否定例

| 対象 | 変更する入力 |
|---|---|
| コールバック | `SegmentRenderer::render` に `OutputDebugStringW`、256 bit 命令や AVX512 を生成する組み込み関数、可変長 `memcpy` を個別に追加。`silence` を `memset` に戻す例も試す |
| 定常補充 | 変換カーネル1つに256 bit 命令を生成する組み込み関数を追加 |
| 表明 | PDB 付き Debug 製品、`build/Common.props` から `NDEBUG` を除いた Release |
| 出力・変換 | `DriverSession` の報告に `std::fputs` を追加。モノ PCM16 → Int16 の `core::copy_block` を `std::memcpy` に変更 |

コールバックと補充の検証用 Release は `out\` 以外へ出力する。実際の逆アセンブルを書き換えて試す場合も次の関数を使う。

1. `[Management.Automation.Language.Parser]::ParseFile` で `scripts/verify.ps1` から `Get-CheckedOutput` と `Assert-Rejected` を取り出す。`scripts/verification/` の `disassembly.ps1`・`realtime-code.ps1`・`linked-image.ps1`・`startup-code.ps1` の関数定義も読み込む。
2. 書き換えた入力では、`/disasm:nobytes` にだけその出力を返すよう `Get-CheckedOutput` を再定義する。入口と呼び出し先を `wavplay::ui`・`wavplay::settings`・`wavplay::playlist` の装飾名・非装飾名へ改名する例も試す。
3. `Assert-RealTimeCode` に PDB を隣に置いた EXE と `dumpbin.exe` のパスを渡す。

## 監査の自己検査

監査合格後、`verify.ps1` は `dumpbin /headers`・`/dependents`・逆アセンブルの出力をメモリ上に複製する。違反を1つずつ加え、同じ監査がその理由で拒否しなければ失敗とする。命令の挿入には実際に見つかった入口を使う。

| 対象 | 拒否する入力 |
|---|---|
| PE・取り込み DLL（9件） | コンソールの副系統、GUARD_CF、`CET compatible`、ネットワーク媒体のスワップ指定欠落、LTCG の印の欠落、パス付き PDB、`repro` 欠落、リスト外の DLL、取り込みの消えた DLL |
| コールバック（19件＋条件付き1件） | 下記16件の挿入、入口の改名、入口の `wavplay::ui` への改名、ラベル削除。呼び出し先が関数として残れば、その関数も `wavplay::ui` に改名 |
| 補充（3件） | `fill_slots` と最初の変換カーネルに各1件の YMM 命令。`fill_slots` に一覧にない RVA を伴う呼び出し |
| CRT | `switch_buffer` に `call _wassert` と `call fputs`。最初の `wavplay::audio` 関数に `call memcpy`（名前のみ・名前と RVA の両形式） |
| 起動 | 起動ガードでの `vmovdqu ymm0,ymmword ptr [rcx]` と `call rax`、初期化関数での `vzeroupper` と CPU 確認前の `run_application` 呼び出し。デストラクター登録での名前と RVA の不一致・範囲外の RVA |

コールバックの挿入先は `switch_buffer` の最初の命令の直後。補充と合わせた基本22件のうち、下記の幅違反2件と補充の YMM 命令2件は命令幅を理由に拒否する。

- **幅**　`vmovdqu ymm0,ymmword ptr [rcx]`、`vzeroupper`。
- **命令と CPU 判定**　`addsd`、`vaddsd`、zmm オペランド、YMM を使う AVX512 の `vmovdqu64`、`__isa_available` の読み取り。
- **呼び出しと分岐**　`OutputDebugStringW` の取り込み呼び出し、`call rax`、`jmp` より前の表を読む switch、`__chkstk`、`operator new`、`memcpy`。
- **逆アセンブル**　存在しない呼び出し先、名前と RVA の不一致、データ行。

名前と RVA の一致する呼び出し、デストラクター登録の絶対アドレス・名前＋RVA の両形式は合格とする。

ビルド設定・マニフェスト・版情報は自己検査の対象外。手動では監査スクリプトの複製で規則を1つずつ無効にし、該当の自己検査が失敗することを確かめる。CRT では対象の規則だけが何も返さないようにする。

## 実装レビューと手動での再現性確認

### 再生経路のレビュー

| 対象 | コードで確認すること | 補足の確認 |
|---|---|---|
| [コールバック](architecture.md#スレッドとリアルタイム境界) | 確保・待機・ディスク I/O・ログ・GUI 呼び出しがない。機械語監査で分からないスピン待ちや処理の意味の変化も調べる | ASan でメモリ境界、出力バッファーの照合で形式と左右順 |
| 公開再生入口 | 最終位置の確定まで排他を保つ | 自動試験で並行再生要求をドライバー照会前に拒否 |
| ファイルと一覧 | open・reopen・読み取り・一覧読み込み中に必要なスレッドのエラーモードが立つ | 空のカードリーダーや光学ドライブがあれば、システムのダイアログなしで除外または読み取りエラーになる |

コールバックの変更時は `playback/segment_renderer.cpp`、`stream::PrefetchRing::Consumer` の `pop`・`read_failed`、`PrefetchRing::pop_block`、`PlaybackSignal` と `core/block_copy.h` のインライン操作を読む。

### 同一条件からの Release 再ビルド

両 EXE は `/Brepro`（cl・link）で時刻と PDB の GUID を内容のハッシュから決め、`/PDBALTPATH:%_PDB%` で PDB のファイル名だけを残す。`/Brepro` は文書化されていないため、次の手順で再現性を確認する。

1. コミット・ツールセット・SDK・ソース配置をそろえ、空の一時ディレクトリ2つを出力先にしてそれぞれ `MSBuild src\app\wavplay.vcxproj /t:Rebuild /p:Configuration=Release /p:Platform=x64 /p:BaseOutputPath=<一時ディレクトリ>\` を実行する。
2. `dumpbin /headers` で [PE の監査](#マニフェスト版情報releaseのpe)と同じく `cv` が `wavplay.pdb` だけを示し、`repro` があることを確かめる。
3. `wavplay.exe` の SHA-256 を比べる。差があれば調査し、原因を説明できるまで再現性を認定しない。

既存 PDB への再リンクでは非増分でも PDB の世代が進み得る。LTCG ではソース配置も生成コードに影響するため、同じ配置の再ビルド同士を比べる。`std::format` を使う試験 EXE は別に扱う。

### Release 2版の配置比較

基準版と候補版の各フォルダーに同じビルドの `wavplay.exe` と `wavplay.map` を置き、対応する `wavplay.pdb` があれば添える。製品を起動せず Windows PowerShell 5.1 で[配置比較コマンド](../scripts/compare-release-layout.ps1)を実行する。EXE と MAP の取り違えなどはエラーになる。

```powershell
.\scripts\compare-release-layout.ps1 -BaselineDir .\out\baseline -CandidateDir .\out\candidate -ReportPath .\out\layout.json
```

画面には主要関数・共有状態の移動量を、JSON には両 EXE の SHA-256 と次の詳細を出す。

- **配置**　対応シンボルと移動量の連続範囲。位置はイメージ先頭からの RVA、移動量は候補版から基準版を引いたバイト数。定数はリンクマップの `__xmm@`・`__real@` を集計し、所属オブジェクトも記録する。
- **命令**　静的にたどれた範囲で64バイト境界をまたぐ命令の関数内位置を示す。再配置による参照先の変位、命令・即値の変更、未確定の差を区別する。固定版 `dumpbin` がなければ命令欄は `Unavailable` とし、配置・セクションの比較を保存する。
- **セクション**　共通の長さでバイト差を数え、追加・削除したバイト数は別に示す。

#### 再生中に動く経路のページ数と行数

画面と JSON の `Summary.Footprints` に、各経路の命令が載る4 KiB ページ数と64バイト行数を「基準 → 候補」で示す。挙動を変えない整理では全経路でページ数が増えないことを確かめる。

| 経路 | 対象 |
|---|---|
| `Callback` | コールバック表の3関数と無音化・停止理由の記録・リングの取り出し |
| `Refill` | `run_producer`・`produce`・`fill_slots`、`GaplessRun` の読み取り・バッチ算出・曲境界、`read_checked_planar`、`read_exact_at` |
| `Control` | 定期起床時の `wait_for_stop` と期限付き待機、再生要求の進捗更新、コントローラーの `poll`、進捗通知 |
| `Display` | 進捗1回分のメッセージループ、ウィンドウ手続き、`refresh`、時刻の文字列、時間欄の文字列保存と差分描画 |

- `scripts/verification/layout-image.ps1` の名前の規則で関数を選ぶ。改名時は規則も更新する。リンクマップの入口から次の命令と関数内の直接分岐をたどり、インライン展開分は呼び出し元に含める。
- 戻りや関数外ジャンプに届かず `int 3` だけで終わる命令は `TrapOnlyInstructions` に分け、ページ・行に数えない。解読不能命令や未解決の間接ジャンプで止まる関数は `OpenFunctions` に数え、その経路の値は下限とする。
- 関数内で実際に通る分岐は区別しない。呼び出し先（CRT・Windows を含む）、データの読み書き、毎回は動かない状態変化・故障・メッセージ処理、形式ごとに1つだけ動く変換カーネルは除く。

### 先読みの実測比較

同じ PC の Release ビルドで AC 電源・電源プランをそろえ、コンソールを前面に保つ。他のビルド・試験・測定は止める。各コマンドが試験用 WAV を生成し、ASIO 機器は不要。リポジトリ直下で実行する。

```powershell
.\out\x64\Release\wavplay_tests.exe --measure-prefetch ext24in32
.\out\x64\Release\wavplay_tests.exe --measure-prefetch-stream ext24in32
.\out\x64\Release\wavplay_tests.exe --check-prefetch-pcm pcm24 2
.\out\x64\Release\wavplay_tests.exe --measure-prefetch-stream pcm24 ASIOSTInt32LSB 2
```

- **初期充填**　`--measure-prefetch` の予熱後の中央値と読み取り回数を比べる。`ext24in32` は 24/32 入力の全件検査を含む。
- **補充**　`--measure-prefetch-stream` で再生中の補充を模擬する。最終行はステレオ PCM24 → 32 bit 整数出力の例。
- **出力照合**　`--check-prefetch-pcm` で PCM16・PCM24 のステレオランプを読み、補充と同じ6条件の全フレームを32 bit 整数出力の左右の期待値・終端と照合する。

両測定の入力は `pcm16`（既定）、`pcm24`、`pcm32`、`ext24in32`、`float32`、`extfloat32`。第2引数には無損失変換できる ASIO 出力型を指定できる。

#### 補充の条件

通知頻度の省略時は製品と同じリング1周8回、音源約13秒で13列を出力する。出力型の後に `2`・`4`・`8` のいずれかを指定すると共通の約30秒の音源を使い、リング生成時に通知間隔を決める。読み取り量と変換バッチは既定のままにする。

1回で次の6条件を順に測る。幅は1ブロックのフレーム数。44.1 kHz・幅16を最初の2系列で共用する。

| 系列 | レートと幅 | 比較方法 |
|---|---|---|
| 幅 | 44.1 kHz で8、16、64 | 1起床の元データ量をほぼ一定にして変換・格納経路を比べる |
| 量 | 幅16で44.1、88.2、176.4 kHz | 元データ量がほぼ1・2・4倍の3点に「CPU 時間＝起床の固定費＋バイト単価×元バイト数」を当てはめる |
| 継続 | 96 kHz・幅256 | 同条件で再測定する。ハーネスを含むプロセス全体の旧 CPU 時間は生産者1起床の値と直接比較できない |

#### 集計と判定

- **測定単位**　`Sleep(10)` ごとにプロセスの読み取り回数と転送バイト数を採る。連続した読み取り周期を1起床とし、最後の変換を含めるため次の読み取りのない周期までの生産者サイクル差を使う。末尾の短い補充も含む。I/O はキャッシュ済み試験用 WAV に対する値。
- **時間**　起動時に時刻カウンター（TSC）を `QueryPerformanceCounter` で校正し、`QueryThreadCycleTime` の差分を µs に換算する。実行コア・周波数に依存する概算のため、同一 PC の補充費用の比較に限る。
- **出力**　初期充填後の起床数、1起床の読み取り回数と生産者 CPU 時間（µs）の中央値・最小・最大、元バイト数の中央値を示す。頻度指定時は元バイト数の最大、初期充填後から最終フレーム取り出し直後までの生産者総 CPU 時間（µs）、これを有効フレームの再生秒数で割った値（µs／再生秒）も出す。
- **成立条件**　各条件で20回以上の起床を観測する。空ブロック・読み取り失敗がなく、全有効フレームを取り出して EOF に達すること。
- **反復**　各構成を3回以上測り、往路と復路で実行順を反転する。各実行の起床中央値を集め、その中央値を代表値、最小・最大を反復範囲とし、比較する2条件の範囲の重なりを記録する。

読み取り単価には変換準備やバッチ公開など、読み取りとともに回数が変わる費用も含む。

| 推定方法 | 条件と計算 |
|---|---|
| 2条件の差 | 入力形式・出力型・レート・幅をそろえ、元データ量がほぼ等しく読み取り回数が異なる2条件で、CPU 時間差を回数差で割る |
| 最小二乗法 | 入力形式・出力型ごとに幅16の3レート×読み取り量3種類の9点に「CPU 時間＝起床の固定費＋バイト単価×元バイト数＋読み取り単価×読み取り回数」を当てはめる |

生の出力とコミット、ツールセット、SDK、最適化、ソース配置、電源条件、実行順は `private/results/` の日付付きフォルダーに保存する。
