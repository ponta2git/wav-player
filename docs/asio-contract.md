# WAV Player の ASIO 契約

`asio::DriverSession` がドライバーを所有し、再生要求の間だけ `DriverLease` が借りる。以下では [ASIO SDK 2.3.4](dependencies.md#asio-sdkの取得) の規定と WAV Player の判断を区別する。ページ番号は `Steinberg ASIO SDK 2.3.pdf`、`asio.h` は `common/asio.h` を指す。

## 仕様とテストの対応

| 契約 | SDK 参照ページ | 模擬 ASIO での検証 |
|---|---|---|
| [クロックと出力ペア](#クロックと出力ペア) | 14–16、19–20、29 | [レート設定・読み戻し、再初期化、ペア消失と有効状態](test-playback.md#模擬asioの初期化出力レート切替) |
| [バッファー幅](#推奨バッファー幅の保持と終了時の方針) | 15、20–21 | [固定幅・正の刻み・2 の累乗、レート復元と解放順](test-playback.md#模擬asioの初期化出力レート切替) |
| [整数](#整数出力の有効幅と配置)・[浮動小数点](#float入力と浮動小数点出力) | 33–34 | [左右の全バイト](test-playback.md#wavrf64の読み取りと形式変換)。PCM16 の全パターン、PCM24/32・Extensible の端値と最下位ビット、非整列・モノ・端数 |
| [開始・排出・停止](#開始から停止まで) | 6、8–9、13–14、20–21 | [同一模擬時刻の先行要求](test-playback.md#リング曲間開始無音と終端)、[最終フレームと直前の故障、Stop で未再生分を捨てる独立キュー](test-playback.md#pausestop再開時の出力) |
| [通知と故障](#任意機能と未定義時の復旧) | 22、25、29–32、`asio.h` | [selector の照会・直接通知、コピー中の再入](test-playback.md#コールバックの競合順序通知)、[停止・解放中の通知と部分失敗](test-playback.md#非同期受付再初期化終了) |

自動判定は模擬時刻と ASIO 出力バッファーまで。物理出力・USB 遅延・実機ドライバーの復帰は[実機試験](test-specification.md#実機試験の手順)で確認する。

## クロックと出力ペア

### サンプルレート

SDK では非対応レートの照会は `ASE_NoClock`、外部クロックによる設定拒否は `ASE_InvalidMode`、クロック喪失通知はレート 0。`asio.h` の `kAsioResetRequest` は Exit・Init による再構成例を示す。

| 場面 | ホストの処理 |
|---|---|
| 開始 | 曲と実レートが異なれば、バッファー作成前に `canSampleRate` → `setSampleRate` → `getSampleRate`。照会中は旧クロックの再通知を許し、設定直前に期待レートを切り替える |
| 異レートの曲間 | 停止 → バッファー解放 → 元レート復元 → ドライバー解放。再初期化後に過負荷通知能力と実レートを調べ、必要なら開始時と同じ順で設定する |
| レート拒否 | 照会で `ASE_NoClock`、設定で `ASE_NoClock`・`ASE_InvalidMode`、または読み戻し値が無効・不一致。曲選択を伴わない要求の先頭は `first_rate_rejected`、一覧の項目や異レートの次曲は `next_rate_rejected`。競合する故障が優先 |

[DriverSession](../src/wavplay/asio/driver_session.cpp) は初回設定前に元レートを記録する。設定エラーでも実レートが変化または不明なら解放時に設定と読み戻しで復元を試す。エラー直後に元の値を確認できた場合は、その後の外部変更を上書きしない。復元失敗時も参照は解放する。

### 出力の選択と割り当て

1. **作成前**　`OutputPair`（1 始まりの奇数）を ASIO の 0 始まりに直す。出力数を調べ、範囲内の左右だけに `getChannelInfo` を呼ぶ。両側に同じ無損失出力形式を要求する。
2. **`createBuffers` 後**　レート、左右の型・有効状態、要求したチャンネル番号を再確認する。
3. **充填前**　左右の A/B 全 4 領域が非 NULL で重ならず、要求バイト数の全域に書き込めることを [VirtualQuery](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualquery) でページごとに確認する。末尾だけ読み取り専用でも拒否する。以後は解放までドライバーが割り当てを維持する。

## 推奨バッファー幅の保持と終了時の方針

`getBufferSize` は現在の条件での推奨幅をフレーム数で返す。SDK は推奨幅の保存・復元を規定せず、`IASIO` と標準の `future` selector に推奨値だけを変更する API はない。

- **作成**　実レート確定後に最小・最大・推奨・粒度を照会する。`BufferSize` 未設定・0 は推奨幅、正値は範囲・粒度を満たす指定幅で `createBuffers` を呼ぶ。
- **終了・再初期化**　`disposeBuffers` で解放し、自動復元は変更したレートに限る。推奨幅を戻すための再作成・再生は追加のコールバック・待機・失敗を招く。ウィンドウ設定は機器解放後に保存する。
- **終了後**　推奨幅の保持は機器依存で、[次回起動や他アプリ](requirements.md#再初期化と終了)に影響する。幅の差だけでバッファー残存や終了失敗と判定しない。[終了直後の値](test-specification.md#再生曲間終了)は後続の診断・設定変更と区別して記録する。

## 整数出力の有効幅と配置

`to_sample_format` が扱う整数型は `Int16`・packed `Int24`・`Int32` と、32 bit 容器内の有効 16/18/20/24 bit。それぞれ LSB/MSB の計 14 型。

- **バイト順**　LSB/MSB は先に置くバイトを指す。容器より有効幅が小さい 8 型は両順とも右詰めで上位を符号拡張する。`ASIOSTInt32LSB16` のコメント「18 bit alignment」は SDK p. 34 と矛盾するため、PDF の 16 bit を採用する。
- **有効幅**　入力 B、出力 N に対し `find_planar_converter` は N ≥ B のときだけ整数出力を許す。`sample × 2^(N − B)` を整数演算で格納し、PCM32 の下位まで保持する。Extensible 24/32 は再生前に全サンプルの下位 8 bit が 0 と確認し、B = 24 とする。

| PCM16 からの出力（32 bit 容器内の値） | −32768 | −1 | 32767 |
|---|---|---|---|
| `Int32LSB16` / `Int32MSB16` | `FFFF8000` | `FFFFFFFF` | `00007FFF` |
| `Int32LSB18` / `Int32MSB18` | `FFFE0000` | `FFFFFFFC` | `0001FFFC` |
| `Int32LSB20` / `Int32MSB20` | `FFF80000` | `FFFFFFF0` | `0007FFF0` |
| `Int32LSB24` / `Int32MSB24` | `FF800000` | `FFFFFF00` | `007FFF00` |

例えば −32768 の出力列は `Int32LSB18` で `00 00 FE FF`、`Int32MSB18` で `FF FE 00 00`。試験は packed LE 入力を符号付き64 bitに復元して期待列を作る。この計算は製品の変換器・型対応表から独立し、上表の固定値でも照合する。

## Float入力と浮動小数点出力

`ASIOSTFloat32LSB/MSB` と `ASIOSTFloat64LSB/MSB` は IEEE 754 の 32/64 bit。Float32 の有効精度は 24 bit。整数と合わせた 18 型から[無損失の組み合わせ](requirements.md#無損失で再生できる組み合わせ)だけを許す。

| 変換 | 出力ビットの契約 |
|---|---|
| PCM16/24 → Float32/64、PCM32 → Float64 | `sample / 2^(B − 1)` の IEEE 表現を整数演算で組み立てる。PCM16 の −32768・0・32767 は Float32 で `BF800000`・`00000000`・`3F7FFE00`。PCM32 → Float32 は拒否する |
| Float32 → Float32 | 符号・指数・仮数の全32 bitを保存する。Float32 入力の整数出力は値にかかわらず拒否する |
| Float32 → Float64 | 正規数では指数フィールドに896を足し、仮数部を29 bit左へ移す。非正規数は整数で正規化する。符号付きゼロと無限大、NaNの符号・quiet/signaling ビット・ペイロードを保存する |

NaN の固定例は `7F800001` → `7FF0000020000000`、`FFC12345` → `FFF82468A0000000`。これらの変換では NaN を quiet 化せず、丸めモード・FTZ/DAZ・例外フラグを変えない。

入力は [WAVEFORMATEX](https://learn.microsoft.com/en-us/windows/win32/api/mmreg/ns-mmreg-waveformatex) に従う。互換性のため IEEE_FLOAT の 16 バイト `fmt` と、`data` 長で補える場合の非 PCM の `fact` 欠落を許す。[EBU Tech 3285 Supplement 1 Appendix A](https://tech.ebu.ch/files/live/sites/tech/files/shared/tech/tech3285s1.pdf)・[ヘッダーと RF64 の検査](architecture.md#コンテナーと64ビット位置)・[再開カーソル](architecture.md#検証と変換)

## 開始から停止まで

SDK では `start` 前に B（半面 1）を充填し、最初の切替は A（半面 0）。ハードウェア始動前に複数の切替が届く場合もある（pp. 8、13–14）。

1. 作成後の `getLatencies` で、指定半面の切替から発音までのフレーム数を得る。SDK に上限はないが、負値と現在レートで 2 秒を超える値は開始前に拒否して解放する。
2. 初回切替が来ない場合に備え A を無音にする。[`StartSilence`](requirements.md#起動とストリームの開始) をブロック単位に切り上げ、各区間の B から数える。0 なら B に先頭音声を置く。同一レートの曲間では無音を挟まない。
3. リング初期充填後、B 充填までに読み取り失敗が分かった場合は開始せず `read_error` を返す。

| 終了の契機 | 音声と位置の扱い |
|---|---|
| 正常終端 | 末尾の有効フレームと出力遅延分を排出する。最後のブロックのゼロ埋めを曲の長さに算入しない |
| 一時停止 | ブロック境界で追加供給を止め、提出済みフレームを同じ手順で排出する。最終ブロックを提出済みなら終端を優先する。`getSamplePosition` が未対応・全0でも処理は同じで、停止・解放中の通知と読み込みスレッドの終了結果を確認してから位置を確定する |
| ユーザーの Stop | イベントで制御側を起こし、追加の切替や排出を待たずに停止・解放する。未再生分の破棄を許し、読み込みスレッド終了後に位置を0に戻す。次の Play で新しくバッファーを作る。初期化済みドライバーを保持するので、Stop で故障を解除したり再初期化したりはしない |

**排出時間**　報告遅延には最低でも B の 1 ブロックを見込み、開始時に 1 ブロックを超えて先行提出した分（無音を含む）を加える。複数の先行要求とブロック未満の端数が重なっても末尾を送れる。報告値に全先行量を含む機器では待ちが長くなる。

一時停止・正常終端では報告より深いキューに備え、排出後も無音で**実時間 2 ブロック分**待つ。位置は進めない。待機・`stop`・`disposeBuffers` 中のドロップアウトも `underrun` とし、次曲に進まない。[停止・再開時のクリックの扱い](requirements.md#無損失で再生できる組み合わせ)

## 任意機能と未定義時の復旧

### 通知の照会と直接通知

`kAsioSelectorSupported` は指定された selector の対応可否を返す。直接通知での返答と、実際に再生が続くかは別に扱う（SDK pp. 29–32）。

| selector | 対応照会 | 直接通知の返答と製品の動作 |
|---|---|---|
| `kAsioSelectorSupported` / `kAsioEngineVersion` | 1 | それぞれ指定した selector の対応可否 / エンジン版 2 |
| `kAsioResetRequest` | 1 | 1。要求を受領し、`reinitialize_required` で現在の再生を終える |
| `kAsioBufferSizeChange` | 0 | 0。動作中の幅変更を拒否し、`reinitialize_required` とする。PDF が許す拒否応答、`asio.h` の旧実装向け注記と整合する |
| `kAsioResyncRequest` / `kAsioLatenciesChanged` | 0 | 0。その場での再同期・再照会は行わず、`driver_error` で停止する |
| `kAsioOverload` | 1 | 1。報告された脱落を `underrun` として記録する |
| TimeInfo / TimeCode、その他の未対応 selector | 0 | 0。TimeInfo コールバックは登録しない |

- **過負荷**　再生要求の初めと再初期化時に `future(kAsioCanReportOverload)` を照会する。`ASE_SUCCESS` は検出・通知に対応。旧ドライバーの `ASE_OK`・`ASE_InvalidParameter`・`ASE_NotPresent` も未対応として許す。
- **競合**　空リング、読み取り失敗、競合書き込みはホストが個別に検出する。コピー中の同一半面への再入も反対半面への並行切替も `underrun` とし、リングを二重消費しない。
- **出力**　Windows の `bufferSwitch` 内で同期コピーし、復帰時に出力を渡す。`outputReady` は次の DMA バッファーへ即時変換できる機器で遅延を 1 ブロック減らせる任意機能（SDK pp. 8、21）。[コールバックの処理制限](requirements.md#再生経路と検証)から、この関数を含めドライバー関数は呼ばない。

### 切替の監視と STA の待機

SDK は `start` 自体の所要時間を定めない。成功後、監視窓全体で切替がなければ `driver_error` とし、停止・解放する。ドライバー関数が戻らなくても別スレッドから強制解放しない。

| 時間 | 計算（ブロック時間は対象数の合計を ms に切り上げる） |
|---|---|
| 制御の起床周期 | `max(500 ms, 1000 ms − 20 ms − 1 ブロック時間)`。1 ブロックが 47 ms 以下なら 933～979 ms |
| 監視窓 | 起床周期と 4 ブロック時間の長い方。1 ブロックが約 196 ms 以上なら後者 |

状態通知では即時に起床し、無関係なイベントやメッセージで期限を延ばさない。[COM STA](https://learn.microsoft.com/en-us/windows/win32/com/single-threaded-apartments) では停止イベントとウィンドウメッセージを一緒に待つ。

- 通常は期限切れを未消費イベントより優先し、再生状態を別に確認する。
- 期限前に投稿済みの `WM_QUIT` は処理数の上限で残っていても優先する。`PostQuitMessage` の終了フラグは投稿済みメッセージが尽きてから届く。終了コードを外側のループへ渡し、再生要求は Stop と同じ `stopped` で終える。

### 部分失敗とセッションの寿命

**作成・開始・停止**　SDK は部分割り当てが残った場合の処理を定めない。サンプル `driver/asiosample/asiosmpl.cpp` は自ら片付ける。正常な `stop` 復帰後は新たな切替がないのが SDK の規定。[製品の後始末](../src/wavplay/playback/segment.cpp)は次のとおり。

| 条件 | 処理 |
|---|---|
| `createBuffers` 失敗、返却アドレスなし | 作成エラーだけを返す |
| 失敗時に 1 つ以上のアドレスあり | 書き込まずに `disposeBuffers` を 1 回試す。成功・`ASE_InvalidMode`（解放済みと両立）なら作成エラーだけ、それ以外は両方のエラーを伝える |
| `start` 失敗 | 切替が始まっている可能性があるため `stop` を試す |
| 停止・解放 | コールバックを切り離し、進行中の書き込みを待つ。停止に失敗し出力がまだ接続中なら両面を無音にし、`disposeBuffers` の暗黙の停止に備える |

[競合試験](test-playback.md#コールバックの競合順序通知)では停止後の非同期切替と `disposeBuffers` 内の同期切替を区別し、別スレッドで止めたコピーの完了まで `detach` が待つことも確かめる。

**セッションの再利用**

- reset・幅変更は同期再生 API が `reinitialize_required` を返す。[コントローラー](../src/wavplay/control/playback_controller.cpp)は停止・元レート復元・解放後に同じ機器を再初期化し、次の Play を待つ。
- クロック喪失・不正な半面番号・出力順序の破綻・解放失敗では次曲に進まない。所有者が旧機器とコールバックを終了させて新しい要求を用意する。
- 借用中に同じ STA のウィンドウ処理から呼ぶ `DriverSession::close()`・`reopen()` はエラーを返し、機器を保持する。`DriverSession` 自体の破棄は契約違反。解放後の参照を防ぐため、デバッガーと利用可能な Win32 標準エラーハンドルに 1 行出力し、`std::terminate()` で終了する。

### エラーの表示

`asio::throw_if_error` は制御スレッドで操作名・`ASIOError` 名・十進値を `std::runtime_error` にまとめる（`ASIO start failed: ASE_HWMalfunction (-999)`）。未定義値は `Unknown` と数値で示す。

| 条件 | 表示 |
|---|---|
| 過負荷照会・元レート復元 | `ASIO overload inquiry failed`、`Failed to restore original ASIO sample rate: setSampleRate failed` にも同じ形式を使う |
| `ASIOBool` を返す `init` | 取得できれば `getErrorMessage` の文を付ける |
| 成功後の値検証 | `Invalid ASIO output latency` などに ASIO エラー値を付けない |
| 単曲の出力ペア拒否 | 範囲内の左右を再照会できれば `…for this WAV: ASIOSTInt16LSB/ASIOSTInt24LSB` のように追記。範囲外は照会せず、出力数・型の再照会失敗時も元の拒否理由を保つ |

後始末も失敗したら最後の操作名と値を外側に置き、先の例外の型・文言・値を原因に残す。開始・停止・解放がすべて失敗した場合、GUI から 3 段ともたどれる。単独の失敗には空の原因を付けない。

| 後始末も失敗した条件 | 外側の操作名 |
|---|---|
| `createBuffers` の失敗後、部分割り当ての解放も失敗 | `ASIO disposeBuffers failed after createBuffers error` |
| `start` の失敗後、`stop` も失敗 | `ASIO stop failed after start error` |
| バッファーの作成成功後、準備・開始・停止などの例外処理中に解放も失敗 | `ASIO disposeBuffers failed during cleanup` |
