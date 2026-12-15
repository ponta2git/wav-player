# WAV Player の再生設計

読み込みスレッドが WAV を左右の出力ブロックに変換し、ASIO コールバックがリングから指定の半面へコピーする。制御スレッドが機器・再生位置・故障を管理する。

- 変更箇所は[コード配置](#現在のコード配置)、確認項目は[変更時の確認](#品質特性と変更時の確認)から探せる。
- 資源の寿命は[区間の準備](#同一レートの区間を準備する) → [開始](#バッファーの作成と開始) → [排出](#提出位置と排出) → [解放](#故障再初期化解放)の順に追う。
- 対応形式・操作は[製品要件](requirements.md)、SDK の規定とホストの判断は[ASIO 契約](asio-contract.md)に従う。

## 層と依存の向き

`src/wavplay/<層>/` と名前空間 `wavplay::<層>` を対応させ、ヘッダーは `src/` からの相対パス `wavplay/<層>/<ファイル>.h` で取り込む。

| 層 | 責務と主な入口 | 直接依存できる製品層 |
|---|---|---|
| `core` | バイト順・整列・ブロックコピー、Win32 の資源・ページ・待機 | なし |
| `audio` | `SampleFormat`、`StreamFormat`、左右の出力を作る変換器 | `core` |
| `media` | `ReadOnlyFile` でファイルを保護し、`WavReader` でヘッダーと位置を管理 | `core`、`audio` |
| `stream` | `GaplessRun` が同一レートの曲を連結。`PrefetchRing` が読み込みスレッドとリングを所有 | `core`、`audio`、`media` |
| `asio` | 登録照会、機器設定、SDK 型と音声型の対応、`DriverSession` による機器の所有 | `core`、`audio` |
| `playback` | ファイル形式と機器能力の照合。`TrackPlayer` が再生要求、`run_segment` が同一レート区間、`SegmentRenderer` が出力を担当 | `core`、`audio`、`media`、`stream`、`asio` |
| `settings` | UTF-8 設定の読み取りと原文を保つウィンドウ配置の保存 | `core`、`asio` |
| `playlist` | UTF-8 一覧とローカル WAV の検証、順序・重複・除外件数の保持 | `core`、`media` |
| `control` | `PlaybackController` が非同期操作を直列化し、再生状態を公開する | `core`、`asio`、`settings`、`playlist`、`playback` |
| `ui` | Win32 ウィンドウ、表示と操作可否、起動引数、単一起動 | `core`、`asio`、`control` |

- `playback` は `play_tracks.h`、`track_player.h`、`playback_types.h` のみ公開する。`control` と `ui` はこの公開型で形式情報を扱う。
- `control` は `playback_controller.h` のみ公開する。`control/playback_controller.h`、UI 全体、`src/app/main.cpp` からたどれる製品ヘッダーと、`settings`・`ui` 用の機器設定・登録の宣言は SDK 非依存に保つ。SDK ヘッダーは `asio/asio_sdk.h` からだけ取り込む。

### 現在のコード配置

GUI の [main.cpp](../src/app/main.cpp) は `ui` と `core` だけを使う。[共有ライブラリ](../src/wavplay/wavplay_core.vcxproj)が[製品ソース](../build/WavplaySources.props)を構成ごとに一度コンパイルする。製品とコンソール試験は `ProjectReference` の `UseLibraryDependencyInputs` で同じオブジェクト一式をリンクする。

| 変更するもの | 実装を読む順序 |
|---|---|
| ファイル形式・無損失変換 | `media/wav_header.cpp` → `media/wav_reader.cpp` → `audio/planar_conversion.cpp`。機器の出力型との対応は `asio/sample_types.cpp` と `playback/output_format.cpp` |
| 先読み・バッファー切替 | `stream/gapless_run.cpp` → `stream/prefetch_ring.cpp` → `playback/segment_renderer.cpp` |
| 開始・停止・機器の再初期化 | `playback/track_player.cpp` → `playback/request.cpp` → `playback/segment.cpp`。クロックの復元とドライバー解放は `asio/driver_session.cpp` |
| 画面・操作・設定 | `ui/player_window.cpp` → `control/playback_controller.cpp`。表示と操作可否は `ui/player_text.cpp`、コントロールと配置は `ui/player_controls.cpp`、設定 I/O は `settings/device_config.cpp` |

## スレッドとリアルタイム境界

| 実行するスレッド | 所有するもの | 他のスレッドとの受け渡し |
|---|---|---|
| UI | 表示ウィンドウ・コントロール・描画済み状態 | 操作を `submit` し、通知を受けて同期済みの状態を読む |
| 制御スレッド（COM STA） | 初期化済みドライバー、所有ウィンドウ、不変の一覧、現在曲と再生要求 | ドライバーの生成・照会・開始・停止・解放を直列化する。待機中も Windows メッセージと操作を処理する |
| 読み込みスレッド | 曲列の準備、ファイル I/O、左右への変換、リングの書き込み側 | 左右の書き込みを終えたスロットだけを公開する |
| ASIO コールバック | 現在区間の読み出し側、選択ペアの出力半面 | 指定半面へのコピー、無音化、ロックフリーなカウンター更新、必要な起床通知を行う |

### コールバックの寿命

SDK のコールバックに呼び出し元を識別する引数はない。`callback_routing` はプロセス共通のコールバック表と `PlaybackSignal` を一度に一つの `Renderer` へ接続する。`CallbackState` は `constinit` と `core::NoDestroy` で静的破棄開始後も状態とイベントを保つ。

1. **制御側**が Renderer を構築し、遅延の設定、B の事前充填、接続と `streaming` の切替を行う。
2. **切替時**は要求の世代と区間の段階を記録し、半面番号を検査する。対象半面を占有してから接続先を読み、世代・段階が一致したときだけ描画して占有を解く。不一致なら新しいリングに触れず占有を解く。
3. **制御側**の `detach` が新規書き込みを遮断し、両半面で進行中の書き込みを待つ。

到達範囲は [segment_renderer.cpp](../src/wavplay/playback/segment_renderer.cpp) の切替・レート通知・ASIO メッセージ・描画、`PlaybackSignal` のインライン操作、`PrefetchRing::Consumer::pop/read_failed` と `PrefetchRing::pop_block`、[block_copy.h](../src/wavplay/core/block_copy.h) のコピー・ゼロ埋めに限る。Renderer は開始前にリング専用ページを指す Consumer と Pause/Stop の atomic への参照を持ち、外側の管理オブジェクトをたどらない。

- 確保・ロック・待機・ディスク I/O・ログ・GUI 操作は禁止。`SetEvent` は生産者の起床閾値到達時と停止・故障の確定時のみ。
- 左右ごとの 128 bit 整数コピーをインライン展開し、CRT コピーと CPU 再判定を避ける。外部バッファーに整列や余分な領域を要求しない。

### 待機とスレッドの設定

`core::wait_for_events_until` は同時に立ったイベントのうち最小番号のものを消費する。制御 STA は起床ごとに最大 32 件のメッセージを処理し、単調時計の期限を再確認する。

| 条件 | 処理 |
|---|---|
| 期限前の `WM_QUIT` | 外側のループに残し、同時に消費したイベントを立て直す |
| 再生待機 | `quit` は `stopped`、待機失敗は `driver_error` |
| リング初期充填待機 | 充填完了を優先。再生通知で起きたら `core::WakeHook` で制御側を呼ぶ |

スレッド名は `WAV Player UI`、`WAV Player control`、`WAV Player reader` を一度設定する。`core/thread_hints` は UI のウィンドウ作成後から終了までと、読み込み側の初期充填完了通知後の補充に Windows 既定の [`system`](https://learn.microsoft.com/en-us/windows/win32/procthread/quality-of-service) を指定する。失敗しても再生を続ける。制御 STA・ドライバースレッドは OS に任せ、優先度・アフィニティ・MMCSS・電源設定・タイマー分解能を変えない。

## 1. ファイルから左右の出力バイト列まで

### 一覧とファイルの保護

`playlist::load` は[一覧](requirements.md#プレイリストと操作)の読込・UTF-8 検証失敗を全体のエラーとし、開けない曲や不正・空の WAV は個別に除く。同一表記のパスで検証結果を共用し、件数・順序・重複は行単位で保つ。起動時に残すのはパスだけで、再生時に開き直す。

- **起動中の Close** は有効な項目の検証前に atomic で調べる。進行中の WAV 検証や同期 I/O は終え、次の項目があれば `nullopt` で中止する。最終項目なら一覧を公開し、機器初期化前に止まる。
- **パス**はローカルの DOS 絶対パス、拡張長 DOS、volume GUID を許す。`ReadOnlyFile` は通常の DOS 絶対パスを拡張長に変換する場合だけ区切りと `.` / `..` を正規化し、末尾の空白・点と表示原文を保つ。
- **実体**は事前検査に加え、開いた後も [`GetFinalPathNameByHandleW`](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-getfinalpathnamebyhandlew)（DOS、次に volume GUID）と `GetDriveTypeW` で確認する。固定・リムーバブル・光学・RAM ディスクだけを許し、ネットワークへのリンクや確認不能な実体は除く。
- **保護**は検証から使用終了まで読み取り共有のみ。書き込み・削除を防ぐ。媒体照会と I/O は呼び出しスレッドの `core::CriticalErrorScope` で囲み、ドライバーのエラーモードを変えずに媒体未挿入などを I/O エラーにする。

### コンテナーと64ビット位置

[ヘッダー解析](../src/wavplay/media/wav_header.cpp)は RIFF/WAVE と RF64 で共通。BW64 は対象外。外側の宣言長は実ファイル長 − 8 バイトと一致させる。各チャンクのヘッダー・本体・奇数長パディングがコンテナーと実ファイルに収まるか加算前に検査する。`fmt` と `data` は各一つ、未知チャンクは長さで飛ばす。

| 対象 | 検査と解釈 |
|---|---|
| [RF64（EBU Tech 3306 §3.4）](https://tech.ebu.ch/docs/tech/tech3306v1_1.pdf) | `RF64/WAVE` 直後に長さ既知の `ds64` を一つ要求。外側と `data` の長さ、Float の `fact` 値は 32 bit 欄が `0xFFFFFFFF` のときだけ 64 bit 値に置換。RIFF の `ds64` は未知扱い |
| `ds64` 追加表 | 固定 28 バイト＋1 件 12 バイトの宣言表が収まれば後続の予約領域を許す。`data` 以外の長さは同じ ID の項目を出現順に使い、欠落は拒否。必要な ID の検索位置だけ保持し、1 回最大 8,184 バイトを参照 |
| `fmt` | 全形式で `blockAlign` と `byteRate` を照合。通常 PCM は 16 または 18 バイト。IEEE Float32 は 16 バイトを互換受理し、18 バイトなら `cbSize=0` |
| [Extensible](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ksmedia/ns-ksmedia-waveformatextensible) | `fmt` は 40 バイト以上、`cbSize` は 22 以上。拡張全体の収まりと SubFormat GUID 全 16 バイトを検査。マスクはモノ 0 / 0x4、ステレオ 0 / 0x3 |
| [Float の `fact`](asio-contract.md#float入力と浮動小数点出力) | 省略可。あれば単一かつ 4 バイト以上。宣言値（RF64 で置換時は `ds64.sampleCount`）と `data` の完全フレーム数を照合。PCM は内容を使わない |

`WavInfo`、`WavReader` の残量・seek、`GaplessRun` の曲長合計、リングの公開・消費カウンター、`TrackPlayer`、UI まで位置・長さは 64 bit。ファイル位置は非負の符号付き 64 bit 範囲、区間合計は加算前に検査する。`PoppedBlock::valid_frames` だけは寸法検証済みの 1 ブロック内の 32 bit 値を使う。

### 検証と変換

1. `WavReader` は同期・キャッシュ付きの `FILE_FLAG_SEQUENTIAL_SCAN` ハンドルで、`ReadFile` ごとに `OVERLAPPED` に絶対位置を渡す。指定位置での EOF・短い読み取りは失敗。残量で位置を管理するため seek に I/O は不要。`ReOpenFile` で検証済みメタデータと独立カーソルを得る。
2. Extensible PCM 24/32 は上位 24 bit が有効。通常構築時に専用ヒープ（最大 64 KiB）で下位 8 bit が全サンプルでゼロか検査する。16 バイト単位の整数 SIMD を使い、末尾 0～3 サンプルはスカラーで処理する。曲間で先読みを止めずに済むよう同一レートの後続曲も開始前に検証し、保護ハンドルからの再開時は結果を継承する。
3. [出力形式の交渉](../src/wavplay/playback/output_format.cpp)で左右が同じ対応型か調べる。`asio::to_sample_format` が SDK 型を記述し、`audio::find_planar_converter` が[無損失な組](requirements.md#入力と出力の一致)にだけ変換器を返す。PCM・Float とも読み込み時に整数演算でモノ複製・ステレオ分離と[ビット配置](asio-contract.md#整数出力の有効幅と配置)を終える。

## 2. ドライバーを開き、一曲を開始する

### 機器の所有と初期化

1. `PlaybackController` は `load_settings` → `load_list` → `open_device` の順に進み、設定と一覧を順次公開する。各段階の入口と単曲 `--wav` 検証後に Close を確認する。
2. 設定エラー・機器未設定では所有ウィンドウを作らず、未設定なら一覧公開後に `NO DEVICE` を報告する。Windows のブロードキャスト送信元をファイル検証中に待たせないよう、非表示の所有ウィンドウは機器を開く直前に作る。
3. [DriverSession](../src/wavplay/asio/driver_session.cpp) が OLE1 DDE を使わない COM STA とドライバーを所有する。x64 登録を確認し、指定 CLSID を IID にも使ってインプロセスの `IASIO` を取得し、所有ウィンドウで初期化する。
4. `TrackPlayer` / `play_tracks` は `RequestClaim` でプロセス内の再生を一つに制限する。`DriverLease` で要求中だけ機器を借り、最後の故障確認と位置確定まで占有する。GUI は一つのコントローラーを使い、同期 API を並行して呼ばない。

### 同一レートの区間を準備する

[run_request](../src/wavplay/playback/request.cpp) は曲列、`RequestOptions`（開始位置、診断、進捗、拒否方針）、`SegmentControl`（Pause/Stop）を別々に受け取る。`RefusalPolicy::record_each` に項目番号を返す進捗がなければ、機器に触れる前に拒否する。

| 担当 | 準備 |
|---|---|
| 制御 STA | 先頭曲を開く。overload 報告能力と元レートを照会し、[実レートを合わせて](asio-contract.md#サンプルレート)出力数・指定ペアの型・バッファー範囲を調べる |
| `asio::select_buffer_frames` | `accepts_buffer_frames` と判定を共有。要求 0 は推奨値、正値はその幅を検証する。粒度 −1 は 2 の冪、正値は最小幅からの刻み、0 は追加制約なし。ペア・型・幅を代替しない |
| 読み込みスレッド | 同一レートの後続曲を検証し `GaplessRun` へ追加する。拒否なら直前までを再生し、異レートなら開いた次曲を次区間へ渡す |
| `SourceCache` | 同一表記のパスで保護ハンドルを共用し、最後の使用時に所有参照を移す。残り使用回数は open 成功後に減らす |

初期充填中の制御 STA は `PrimingPoll` で進捗と操作を調べ、読み込み側の曲列・キャッシュ・拒否記録には触れない。読み込み側は後続曲を開く前に Stop と世代・段階の変化を調べる。検証中の一曲と短縮した区間の充填を終え、`createBuffers` 前に停止できる。Pause は準備を打ち切らない。

`GaplessRun::advance_track` は曲末を確定し、所有権を移して seek(0) してからブロックが満杯かを調べる。1 ブロックが複数曲にまたがってもフレーム順を保ち、読み込み失敗を伝える。

### バッファーの作成と開始

1. 制御側はコールバック表と通知先を用意し、初期充填した幅で選択ペアに `createBuffers` を呼ぶ。[実レート・左右の型と有効状態・4 半面の検証](asio-contract.md#出力の選択と割り当て)を行い、出力遅延が負か 2 秒を超えれば開始前に拒否して解放する。
2. Renderer が A（0）を無音にし、B（1）から `StartSilence`（既定 100 ms、0～1000 ms）を整数ブロックに切り上げて出す。0 なら B に先頭の PCM を置く。初期充填後に生産者の失敗が判明すれば開始せず `read_error` を返す。
3. `start` 内の最初の A にも応じられるよう、先に Renderer を接続する。成功後に `playing` と Play の完了番号を公開する。

`PlaybackDiagnostics::buffer_capabilities` に幅選択前の確定レートと有効範囲、`BufferSetup` に作成後の検証を通った実幅を記録する。双方を区間別に保持し、次の Play・再初期化で消す。

## 3. 曲間、一時停止、エラーの境界

### 提出位置と排出

Renderer の `progress_frames_` は開始無音と末尾のゼロ埋めを除く提出済み PCM だけを数える。`TrackPlayer` は区間内の各曲長から曲番号・位置を求める。異レート間で合算せず、先読みカーソルや `getSamplePosition` から聴取位置を推測しない。

| 境界 | 供給と停止 | 位置と次の開始 |
|---|---|---|
| 同一レート・互換曲 | 同じリングでブロックの余りを次曲で埋める | 無音を挟まず次曲へ |
| 正常終端 | 末尾をゼロ埋めし、提出済み PCM を排出して停止 | 最終曲は `completed` と曲末位置。異レートなら区間解放後に機器を開き直す |
| Pause | 次の取り出し前に供給を止めて排出。最終ブロック提出済みなら終端優先 | 停止・解放成功後の位置を保つ。保護中のファイルから独立カーソルと新しいリングを用意し、開始無音を経て再開 |
| Stop | 要求フラグと既存イベントで制御側を起こし、排出を打ち切る | 停止・解放・読み込み終了後に位置 0。選択を保ち、次の Play は選択曲の先頭から |
| 曲ごとの拒否 | 次曲の読み取り・無損失変換・レート・幅の拒否で停止 | 該当項目を選択し、位置 0 の `stopped` と理由 `track_error` を公開。別の曲を選択可能 |

[排出](asio-contract.md#開始から停止まで)は出力遅延と始動前の先行提出をフレーム単位で考慮し、さらに実時間で 2 ブロック分の無音を返す。Pause/Stop で波形を変えず、ゼロクロス待ちやフェードも行わない。

異レートの曲間は停止・バッファーとリングの解放後、`DriverLease::reopen` が元レートを復元して機器を解放する。同じ CLSID・所有ウィンドウで再初期化し、能力と実レートを再照会する。再 open 失敗時は機器を保持しない。[推奨幅の復元](asio-contract.md#推奨バッファー幅の保持と終了時の方針)のための `createBuffers`・`start` は行わない。

### 故障、再初期化、解放

`PlaybackSignal` のトークンは要求の世代・段階・停止理由を含む。`try_begin` はアイドル時の故障確認と次世代の公開を compare-exchange で結び、独立カーソル作成中の通知も保つ。期待クロックは未使用スロットに書いてから段階を公開する。

**優先順は故障 → 再初期化 → Stop/Pause/EOF**。Pause/EOF の排出中も Stop を受け付ける。

| 契機 | 処理 |
|---|---|
| 空リング・読み込み失敗・半面や順序の異常・競合・overload・クロック喪失 | コールバックが理由を確定し、以後は無音を返す。制御側が停止し、生産者の例外は join 後に `read_error()` → `RequestProgress::fault_error` → `TrackPlayer::result_cause()` で UI へ渡す |
| 切替不着 | `start` 成功後、区間ごとの[監視期限](asio-contract.md#切替の監視と-sta-の待機)に `switches_` が変わらなければ `driver_error`。進捗・メッセージ・無関係な通知で期限を延ばさない |
| reset・buffer-size-change | `reinitialize_required` を返す。`TrackPlayer` は待機中も `idle_fault_event` / `take_idle_fault` で監視する |

**再初期化**ではコントローラーが `reinitializing` を公開して保留操作を取り消す。以降は Close だけを受け付け、届いたらドライバー呼び出しの境界で再初期化を打ち切る。

1. 旧機器を解放する。`TrackPlayer::prepare_release` は正常な復元レート通知を許し、既存の故障と Release 中の通知を保持する。解放中の reset・buffer-size-change は進行中の再初期化に合流させる。
2. 同じ STA・CLSID・ウィンドウ・起動時設定で初期化する。保護中の WAV は保持し、成功時は位置 0 で停止する。次の明示 Play で幅・出力・リングを準備する。
3. 新しいドライバーの初期化・照会中の再発、復元・再 open の失敗、致命的な故障は `failed` とし、再試行を繰り返さない。

**区間の解放**は開始を試みた場合、`stop` → コールバック切離し → 進行中の書き込み完了 → `disposeBuffers` → 生産者の join の順。`stop` 失敗時も切離してから両面を無音化する。切離し後の切替は書き込まない。元レートの復元を読み戻しで確かめ、拒否されても機器の参照を解放する。

- [部分失敗](asio-contract.md#部分失敗とセッションの寿命)でも後始末する。制御側の [`asio::throw_if_error`](asio-contract.md#エラーの表示) が操作名・エラー名・数値を残し、後始末の失敗には元の例外を入れ子にする。コールバックでは例外を生成しない。
- 同期 API の `TrackPlayer::stop()` は停止後の位置を戻す。再生中は `request_stop` を使う。アイドル時の非同期操作を次の Play へ持ち越さない。Pause/Stop 後は検証済み選択曲と初期化済み機器を保ち、リングと ASIO バッファーを解放する。故障した要求は再開しない。

## 4. 操作画面、設定、実機の接続

### プロセス起動と設定

1. `main.cpp` は CRT の `__wargv` を `ui::parse_player_options` に渡し、実行ファイル隣の `playlist.txt` か単曲 `--wav path` を選ぶ。単独の `--help` / `/?` と引数エラーは機器初期化前に処理する。`CommandLineToArgvW` / SHELL32.dll は直接取り込まない。両 EXE の [app.manifest](../build/app.manifest) が PerMonitorV2、Common Controls v6、通常ユーザー権限、長いパス対応を宣言する。
2. 設定・機器を開く前に `ui::SingleInstance` がユーザー SID とセッションの `Local` 名前空間で[単一起動](requirements.md#単一起動)を判定する。先行 GUI の準備・終了を最大 5 秒待ち、終了済みなら再取得、無応答・期限超過ならエラーとする。後発は先行 PID に[前面化権限](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-allowsetforegroundwindow)を渡す。
3. 実行ファイル隣の [`settings.ini`](requirements.md#設定と診断)（UTF-8、上限 1 MiB）から `settings::DeviceConfig::apply` が明示値だけを既定値に重ね、`asio::DeviceSettings::validate` が検証する。機器・ペア・幅・開始無音は起動時に固定し、曲間や再初期化では能力だけ取り直す。

**配置**は UI が同期済みの状態から通常時の外枠を得て、初回から `SetWindowPlacement` で[復元](requirements.md#ウィンドウ配置の復元と保存)する。起動時の設定読込に成功した場合だけ、制御側が機器解放後に原文を再読し、`Window` の既知キーを更新する。失敗時は旧ファイルを保ち、終了エラーを公開する。

### 操作の受付と完了

`PlaybackController::submit` と `select_track(index, play)` は固定 32 件のキューに登録し、完了を待たず受付番号を返す。`PlaybackSnapshot` の `accepted` は最後の受付番号、`settled` は完了・取消しが確定した最後の番号。状態欄は確定状態、保留欄は未確定操作を示す。

| 条件・操作 | 扱い |
|---|---|
| 拒否 | 満杯、範囲外選択、空一覧への Play、故障・終了・再初期化中の通常操作は 0 を返す |
| Close | 満杯を迂回し、以後の受付を閉じ、保留操作を取り消して停止 |
| Select | `selected_index`（選択行）と `current_index`（再生曲）は独立。選択だけで音や時間表示を変えない |
| 停止中の連続 Select | 直後が Select または Select and Play なら末尾だけ開いて検証し、先行番号も同じ結果で確定。Play/Pause/Stop をまたいでまとめない |
| Play | 未選択なら先頭曲、Pause 後は保持位置、Stop 後は選択曲の先頭から。`start` 成功で完了 |
| Pause・Stop | 停止・解放・生産者の終了後に完了 |
| Select and Play | 進行中の要求を Stop し、解放後に指定曲の先頭から新規要求を開始。同じ曲の再選択も同様 |

**配送**ではキューが空から非空になるときと Close 時に、アイドル用と再生用のイベントをロック外で通知する。制御 STA は準備の境界・開始成功・待機復帰で最大 32 件を扱い、実行可能な残りを再通知する。`poll` は進捗とキューを同じロックで確認し、Pause/Stop などの完了を待つ Play はキューに残す。メッセージ処理はロック外で行う。

**曲の所有権**は絶対インデックスの変更時に更新する。一覧は `shared_ptr<const vector<wstring>>` で制御側・`TrackPlayer`・表示が共有する。制御側は更新中のスナップショットをロック外で参照しない。現在曲の Pause・再 Play と将来の重複に必要な保護ハンドルを残す。

**項目の拒否**では `next_track_rejected` / `next_rate_rejected` と理由を返す。選択・検証時の媒体エラーは項目単位に扱い、幅不一致は指定値・min/preferred/max・粒度・レートを示す。`bad_alloc`、論理エラー、再生中の読み取り失敗、ドライバー・後始末の失敗は致命的な故障とする。

### 状態通知と描画

#### 変更を UI に渡す

1. 制御側が mutex 下で状態と `revision` を更新し、`wait_for_change` の待機者を起こす。通常進捗は提出済みフレーム数から求めた曲番号か整数秒が変わったときだけ公開する。`ChangeListener` は通常 `changed`、進捗だけなら指定時の `progressed` に一度通知する。ロック中なのでコントローラーを呼び戻さない。
2. UI は未処理分を一つの `PostMessageW` にまとめ、サイズ変更中などのモーダルループでも処理する。処理の先頭で保留印を解除する。投稿失敗・通知先なし・強制更新ではイベントを使う。待機失敗は一度だけ表示し、50 ms 後に再試行する。常時タイマー・ポーリングは使わない。
3. `revision` は再読の目安で、正本はロック下の `PlaybackSnapshot`。`snapshot()`、`snapshot(into)`、`wait_for_change` は完全な状態を返す。`refresh_snapshot` は前回描画に成功した同一曲の通常進捗だけ `revision` と `position_frames` を更新し、初回・曲境界・操作・故障・強制更新は完全コピーする。描画失敗時は描画済みとしない。
4. 最小化中は進捗の版だけ記録し、状態・故障・Close の通知は続ける。復帰時は完全な状態を一度読む。

操作可否は `command_state()` が同じ mutex で得た必要値を、表示と共通の `ui::available` で判定し、受付時にも再検査する。

#### 表示と入力

- **文字列**は `player_text.cpp` が HWND に触れず生成する。曲の 64 bit フレーム数をレートで整数除算し、バッファー時間は小数第 3 位で偶数丸めする。正の整数レートが不明なら ms・Hz を省く。要求・照会済み能力・直近の実幅を分けて表示する。
- **故障**は `faulted()` で判定する。`read_error` は固定文に生産者の例外を添える。入れ子の原因は外側から最大 4 段、Win32 エラーは `FormatMessageW` で示す。
- **一覧**は `PlayerControls` が標準の単一選択 ListBox とシステムフォントを所有し、元の順序を保つ。不変一覧の交代時だけ `LB_INITSTORAGE` で再構築し、フォント・DPI 変更時に実幅を測り直す。
- **Buffer/File/Error** は Tab 移動、選択・コピー、折返し・スクロールに対応する。通常描画は文字列の作業領域を共用し、`SetWindowTextW` 成功後だけ表示キャッシュと交換する。同じ文字列なら選択・スクロールを保つ。

**時間欄**は標準ラベルをサブクラス化し、クラス・文字列保持・メッセージ・位置・フォント・色を保つ。毎秒の全行再描画を避けるため標準の再描画を抑えて文字列を保存し、`PlayerControls` が描く。サブクラス化失敗時は標準ラベルを使う。

| 条件 | 再描画 |
|---|---|
| 直前の表示が既知 | 変更文字と、字形のはみ出しに備えて両隣 1 文字を背景ごと描く。幅・末尾の変更時は変更箇所から右端まで。欄は無効化しない |
| `WM_PAINT`・`WM_PRINTCLIENT`、故障表示後など直前の表示が不明 | 欄全体に保持文字列の先頭 127 文字までを描く。時間文字列はこれより短い |
| 127 文字超の更新、描画失敗、設定変更通知（フォント不変を含む） | 欄を無効化して全体描画へ |

**キー入力**は `player_window.cpp` が修飾なしの Space/Escape を子への配送前に処理し、自動反復を無視する。Tab・アクセスキーは `IsDialogMessageW`、ボタンの Enter は `DM_GETDEFID`、リストの Enter は選択曲の再生に使う。再アクティブ化時のフォーカスは有効で表示中の元の子、有効なリスト、メインウィンドウの順。編集入力がないため `ImmDisableIME(0)` を UI スレッドだけに適用する。

### 通常終了、UI 故障、セッション終了

1. UI が Close と配置を渡し、通知先を保って待つ。所有ウィンドウの `WM_CLOSE` や制御スレッドの `WM_QUIT` が先行した場合、後着の UI の Close は受付番号 0 で配置だけを保存に使う。
2. 制御側がドライバー → WAV → 所有ウィンドウ → STA の順に解放し、配置保存後に `closed` を公開する。
3. UI はウィンドウを破棄して join する。終了中に初めて出たエラーは表示し、再 Close で非ゼロ終了する。外部 `WM_QUIT` は確認を待たず故障時の終了コード 1 を優先する。破棄済みなら `closed` 確認後に故障を読み直して終了コードへ反映する。

**UI 故障**では通常描画を止める。`show_text` と `PlaybackController::closed()` で文字列コピーに依存せず Close・解放・表示を完結させ、状態/Stop/Close は故障直後と新しい版でだけ更新する。ウィンドウ破棄後も通知オブジェクトを制御側の解放まで保持する。

**セッション終了**では `WM_QUERYENDSESSION` に副作用なく TRUE を返し、取消しの `WM_ENDSESSION` は無視する。確定時は Close を送り、投稿先を外してイベントで `closed` を最大約 4 秒待つ。`ShutdownBlockReasonCreate` で理由を示し、`QS_SENDMESSAGE` だけを処理して同期メッセージに応じつつ入力・投稿処理の再入を防ぐ。期限後は OS に制御を戻し、ウィンドウが残れば通知先と通常の終了処理を復元する。

## チューニングの入口

### ファイル I/O とリング

| 調整箇所 | 値と境界 |
|---|---|
| `WavReader::staging_bytes` | `ReadFile` は最大 8 KiB。読み込み側のスタックにキャッシュライン整列した作業領域を一つ置き、変換まで同期的に貸す |
| `WavReader::validation_bytes` | 24/32 の全件検証用に最大 64 KiB。[区間開始前に検証](#検証と変換) |
| `stream::PrefetchPolicy` | 目標約 2 秒、短い曲列は終端まで。左右と管理ページの実コミット合計は 16 MiB 以下。既定の補充通知は 1 周 8 回が目安。容量を 8 で割った商（端数切り捨て、最小 1）をブロック単位の通知間隔とする |
| `GaplessRun::next_batch_blocks` | 準備時に現在曲の入力 8 KiB を目安にブロック数（最小 1）を決める。曲末を含むブロックで区切り、次の補充から新しい入力幅を使う |
| `plan_block_shape` / `plan_ring_layout` | 桁あふれを防いで幅・周回容量を計算し、予算にステレオ 2 ブロックが収まらなければ開始前に拒否 |

左右は常に同時に所有・公開し、別ブロックは別ラインに置く。片側 32 バイト以下は同じ 64 バイトラインの前後半、それを超えれば独立平面を使う。`channel_offset` は右の位置、`plane_bytes` は周回幅を表す。

生産者はバッチ上限を空き容量・リングの折返し・未消費量で絞り、`PlanarBlocks` へ直接変換する。密なスロットはまとめ、整列の隙間があれば一定の stride で進む。空要求は 0、部分ブロックは要求範囲だけを扱う。

- `check_planar_blocks` は I/O 前に `_umul128` でブロック幅と最後のオフセットの積を検査し、末尾の加算、実アドレス、左右の重複を調べる。
- 外接範囲が重なる場合、stride を S、有効幅を B、左右の基点間距離を S で割った余りを r として、`r ≥ B` かつ `S − r ≥ B` を要求する。

[生産者](../src/wavplay/stream/prefetch_ring.cpp)はリング満杯または区間末まで初期充填してから公開する。曲間で読み終えた曲の参照を落とし、読み込み失敗は消費側に伝える。

| 条件 | スレッドと資源の寿命 |
|---|---|
| 区間全体が収まる | 開始前に join する |
| 収まらない | 最終ブロック公開後も最後のファイルを保持して待つ。待機失敗で先に終了しても公開済みデータは読める |
| `run_segment` 復帰・例外 | `queue.stop()` で起こして join する。例外時はリング破棄時に同じ処理を行う |

### メモリ配置

[`core::PageAllocation`](../src/wavplay/core/memory.cpp) は `VirtualAlloc` の要求量とページ単位の実確保量を区別する。最小・最大ワーキングセットを実確保量だけ広げて `VirtualLock` を試し、解放時に戻す。移動時は調整量も移す。固定を拒否されたら調整を戻し、ページング可能なまま使う。

| 対象 | 配置と同期 |
|---|---|
| `ResidentObject` | リング管理情報・Renderer・Pause/Stop フラグを各専用ページで所有 |
| リング管理情報 | 不変レイアウト、生産者カーソル、消費者カーソルを各 128 バイト（隣接キャッシュライン対）に分離し、書き込みの干渉を避ける |
| Renderer | 先頭の対はコールバック専用、次の対は低頻度の行と制御側との共有行。定常 PCM 切替は 3 行を使う。制御側は接続中 `progress_frames_` と `switches_` だけを読み、切離し後に書き込み終了と同期して最終値を確定 |
| 共通の `CallbackState` | 経路の行と通知・SDK コールバック表の行を 1 組 128 バイトに収める |

`main.cpp` は単一起動確定後・機器初期化前に `core::lock_process_image` を一度呼び、`__ImageBase` から `SizeOfImage` 分（ヘッダーと全セクション）を終了まで固定するよう要求する。`/SWAPRUN:CD,NET` はリムーバブル・ネットワーク媒体のイメージをページングファイルへ写す指定。

リング初期充填で全ページに触れる。`BufferSetup` に音声平面・管理情報・Renderer・要求フラグ・実行イメージの 5 種類の固定結果を残し、診断コマンドで確認する。共有 CRT ヒープ、ドライバー DLL・バッファー、OS、各スレッドのスタックは対象外。

### 変換カーネル

| 経路 | 処理 |
|---|---|
| 整数出力 | 選択時にバイト順と有効幅を確定し、左右分離・反転・複製を直接行う。32 bit 容器では上位配置の中間値を出力有効幅へ算術右シフトし符号拡張。MSB は可能なら shuffle に反転を含め、LSB 同幅モノは一括コピーを両側に使う |
| Float32 同幅 | PCM32 と同じコピー・左右分離・バイト反転 |
| PCM → Float、Float32 → Float64 | 4 サンプルずつ整数演算で IEEE の符号・指数・仮数を組む。`PABSD` で INT32_MIN の大きさを 0x80000000 とし、`VPSLLVD` で正規化する。Float32 の非正規数を含むベクトルだけ追加で正規化 |

[浮動小数点の契約](asio-contract.md#float入力と浮動小数点出力)に従い、符号付きゼロ、無限大、NaN の符号・quiet/signaling ビット・ペイロードを保つ。FTZ/DAZ や MXCSR の状態には依存しない。

128 bit 整数 SIMD の非整列ロード・ストアも有効範囲に限る。入力の padding やスロット間の隙間は使わない。

- packed24 の 16 バイトロードは残量で制限する。32 bit 整数への 2 ロードは 24 バイトに収め、Float 用は 4 サンプルを 8＋4 バイトずつ読む。
- Float32 → Float64 は 2 フレームずつ、各チャンネル 16 バイト以内で書く。
- 固定幅の 2・4・8 フレームに満たない末尾はスカラー処理する。

## 命令セットの前提

[対象環境](requirements.md#対象と配布)は Windows 11 25H2 以降の x64。製品と試験の通常コードは `/arch:AVX2` でコンパイルする。

- **起動時の判定**は [cpu_features.cpp](../src/wavplay/core/cpu_features.cpp) で行う。CPUID で AVX2、BMI1/BMI2、LZCNT、MOVBE、FMA、F16C 等を、`GetEnabledXStateFeatures` と Windows の照会で XMM/YMM の保存と AVX/AVX2 の利用可否を調べる。非対応なら固定メッセージを表示し非ゼロ終了する。
- **起動ガード**の `src/app/startup.cpp` と `core/cpu_features.cpp` だけは SSE4.2 に限定し、LTCG から除く。通常の CRT 起動を保ち、判定前・非対応時の終了経路は製品側の CRT 初期化、TLS callback、登録した終了処理を含めベースライン命令に限る。Windows・プリビルド CRT 内の判定は信頼する。
- **再生中**は変換ループ・コールバックで再 dispatch せず、浮動小数点演算・AVX512 を使わない。機器の double クロックも `asio/clock.h` のビット比較で検査し、signaling NaN 例外や MXCSR 変更を避ける。版ごとの意図しない命令幅変更を防ぐため、コールバックと変換を含む定常補充では 256 bit 命令を使わない。[Release 監査](test-build.md#コールバックと起動時の生成コード)で YMM オペランド、`vzeroupper`、`vzeroall` を拒否する。

[共通ビルド設定](../build/Common.props)で C++23（`LanguageStandard=stdcpp23`、`/std:c++23preview`、`_HAS_CXX26=0`）に限定する。`_WIN32_WINNT`・`WINVER` は `_WIN32_WINNT_WIN10`、`NTDDI_VERSION` は `NTDDI_WIN11_GE`（25H2 と共通の 24H2 API 集合）。SDK 更新時も最低 OS に合わせて API の可視範囲を見直す。`NDEBUG` は Release のみ。

CET シャドースタックと CFG の call/ret・間接呼び出し検査は同一プロセスのドライバーにも及ぶ。実行環境を変えないため `/CETCOMPAT:NO` とし、CFG と Spectre 緩和も有効にしない。信頼できない WAV にもこれらの緩和は働かない。入力時にヘッダーと範囲を検証し、Release で PE の GUARD_CF（0x4000）と CET compatible の不在を監査する。方針変更時は設定・監査・設計を同時に更新する。

## 最適化の方針

- Release は起動ガード以外を `/GL` でコンパイルし、各 EXE を非増分 `/LTCG` でリンクする。Debug・Debug-ASan は全体最適化を使わない。
- [WavplaySources.props](../build/WavplaySources.props) で `ui`・`settings`・`playlist` はサイズ優先の `/O1`、制御 STA を含む他の製品コードは速度優先の `/O2`。LTCG の共有インライン関数・テンプレートの生成元はリンカーが選ぶので、名前空間だけでは展開後の最適化水準を判定できない。
- Release の `.obj` は中間表現で、リンク時の `/FAcs` には `/OPT:REF` で消える関数も含み得る。監査には最終 `wavplay.exe` の機械語を使う。`/OPT:ICF` は明示しないが、関数ごとに異なる番地の保証はない。
- 曲境界の所有権更新を通常の読み取りに展開しないよう `GaplessRun::advance_track` は `noinline` とする。`PoppedBlock` の状態と有効フレーム数は 64 bit レジスターで返す。実行時間・命令数と音質・消費電力は別々に測る。

## 拡張点

- **画面**は `ui` から `ChangeListener` と同期済みの状態を使い、制御側の公開ヘッダーを SDK 非依存に保つ。
- **曲列・コンテナー**は `playlist::parse/load`、`media` の検証、`run_request` の区間準備で扱う。形式分岐を GUI・コールバックに広げず、検証済みの所有権と曲内フレーム位置を保つ。
- **機器・ペア**は起動時に手動設定する。切替を追加するなら制御側で停止・再初期化し、準備後は明示 Play を待つ。

## 品質特性と変更時の確認

[ISO/IEC 25010:2023](https://www.iso.org/standard/78176.html) の保守性・信頼性・性能効率性を、変更した境界に応じて確認する。

| 変更箇所 | 確認すること |
|---|---|
| 層・ヘッダー・ビルド登録 | `scripts/check-project-layout.ps1` で依存、公開ヘッダー、SDK への推移的依存、製品・試験と Visual Studio の[登録](test-build.md#ソース登録とビルド設定)を確認 |
| 入力・変換・リング寸法 | 拒否時は位置と出力を保持する。[変換試験](test-playback.md#変換器と出力領域)では独立した期待バイト列、保護ページ、スロット間の隙間で入力末尾・左右・有効幅を確認。RF64 は 4 GiB 境界でシーク |
| コールバック・停止・クロック | 確保・待機・I/O がないことをソースと [Release の機械語](test-build.md#コールバックと補充)で確認。[模擬 DAC の時系列と故障注入](test-playback.md#pausestop再開時の出力)、解放後の状態で Pause・Stop・EOF・再初期化を区別 |
| メモリ・先読み・表示 | 初期充填と補充、ページ固定と解放、状態公開・通知・描画を分けて観測。[先読み比較](test-build.md#先読みの実測比較)は同じ入出力形式で行い、物理出力と聴感は[実機試験](test-specification.md#実機試験の手順)で確認 |
| 挙動を変えない製品コードの整理 | コメント・表明以外の変更は機械語や定数を動かし得る。[配置比較](test-build.md#release-2版の配置比較)でコールバック・補充・変換カーネルと定数の番地が変わらず、再生中の 4 経路のページ数が増えないことを確認 |

### テストの構成

`tests/wavplay_tests/` は製品と同じ構成の共有オブジェクトを使う。`DriverSession` の生成関数 `asio::ActivateDriver` に自作の模擬 ASIO を渡し、グローバルな差し替え口は設けない。実行手順と合否は[試験仕様](test-specification.md)を参照する。

| 配置 | 担当 |
|---|---|
| `framework/`、`suites/suites.h` | `TestSuite`、期待値判定、ハング・異常終了報告、群単位の子プロセス分離。既定の最大並列数 4（`--jobs N`）。`--list`、`--suite`、`--in-process` で範囲を選ぶ |
| `fixtures/`、`doubles/` | WAV 生成、製品と独立の `sample_oracle`、ファイル・スレッドを止めるゲート、模擬 ASIO と停止時に未再生分を捨てる模擬 DAC |
| `suites/<層>/` | 変換と型は直接試す。`core`～`asio` の試験は再生層・コントローラー・GUI・再生用 fixture を直接取り込まず、`asio` より下位は模擬 ASIO も使わない |
| `suites/playback/`、`control/`、`ui/` の試験群 | 区間の音声と停止、異レートの機器呼び出し順、入出力形式の時系列、操作番号と実ウィンドウの接続 |
| `diagnostics/` | `--probe-asio`、`--probe-asio-rate-lifecycle`、`--audition-asio*`、`--measure-prefetch`。`--measure-prefetch-stream` は入力形式・出力型・通知頻度を選べる。`--check-prefetch-pcm` は補充の全 PCM と終端を照合。実機・測定の入口ではイメージ固定を一度試す |

`scripts/verify.ps1` は構成別のビルド・静的解析・試験を実行する。`scripts/verification/` の[監査](test-build.md)でビルド設定・PE・生成コード、[自己検査](test-build.md#監査の自己検査)で違反の検出を確かめる。機械語監査は `disassembly.ps1` を共用する。
