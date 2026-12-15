# WAV Player の開発手順

[ビルドと起動](../README.md#ビルドから再生まで) → [コード配置](architecture.md#現在のコード配置) → [変更箇所別の確認](architecture.md#品質特性と変更時の確認) → [全検証](test-specification.md#ローカルとciの全検証)

## 記録の保存先

`docs/` には現行の要件・設計・契約・試験手順・開発手順だけを置く。実験値や作業経緯は公開ファイルのコメントにも書かない。以下は Git 管理外とする。

| 保存先 | 内容 |
|---|---|
| `private/notes/`、`private/experiments/` | 実験メモ、検討中の実験仕様 |
| `private/results/`、`private/publication/` | 実機記録、公開準備の監査記録 |
| `out/` | ビルド生成物と再生用フォルダー |
| `external/asiosdk/` | [取得した ASIO SDK](dependencies.md#asio-sdkの取得) |

## 変更の流れ

`main` の更新は所有者が行う。直線履歴を保ち、所有者を含め削除と force push を禁止する。

| 変更 | 反映手順 |
|---|---|
| 通常の変更（エージェントによる変更を含む） | 作業ブランチから PR を作り、最新の `main` に追従する。[`Full verification`](test-specification.md#ローカルとciの全検証) の成功後、所有者が差分を確認してマージする |
| 所有者が軽微と判断した変更（文書の訂正など） | 所有者が `main` に直接 push し、その後の `Full verification` の結果を確認する |
| MSVC 更新 | 専用 PR で [固定版](../Directory.Build.props)、[インストール構成](../.vsconfig)、CI で不足時に使う公式インストーラーとハッシュをそろえる。新版で Release の機械語監査を含む全検証を通してからマージする |

外部の PR・Issue も受け付け、採否と対応時期は所有者が判断する。承認レビューは必須としない。[エージェント](../AGENTS.md)の作業は変更内容とローカル検証結果の報告まで。push・PR 作成は明示して依頼する。

## コミット前の確認

**初回設定**　クローンごとに公開用の氏名・メールを設定する。GitHub の noreply アドレスも使える。

```powershell
git config --local user.name "YOUR_PUBLIC_NAME"
git config --local user.email "YOUR_PUBLIC_EMAIL"
```

**毎回の確認**　著者とコミッターを公開用設定と照合し、追加対象と差分を点検する。ファイルの追加・移動・改名・削除時は[公開対象一覧](../build/public-files.txt)と Visual Studio の登録を同時に更新する。

```powershell
git var GIT_AUTHOR_IDENT
git var GIT_COMMITTER_IDENT
git status
git diff
git diff --cached
git diff --check
git diff --cached --check
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\check-public-source.ps1 -Tracked
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\check-project-layout.ps1
```

[構成の自動検査](test-build.md#ソース登録とビルド設定)に加え、本文・コメント・氏名・メール・コミットメッセージをコミット前と push 前に自分で確認する。

## バージョンとタグ

| 段階 | パッチ | マイナー | メジャー |
|---|---|---|---|
| `0.x` | 互換性を保つ不具合修正 | 機能追加、互換性を変える変更 | — |
| `1.0.0` 以降 | 互換性を保つ不具合修正 | 機能追加 | 互換性を壊す変更 |

`0.x` では互換性への影響を PR に記す。設定形式・起動引数・基本操作の互換性を維持すると決めた時点で `1.0.0` に進む。文書だけの変更では通常、版を上げない。

1. **版を更新する。** 同じ PR で[リソース](../src/app/wavplay.rc)と[マニフェスト](../build/app.manifest)の Windows 製品バージョンをそろえ、変更点を記す。形式は `メジャー.マイナー.パッチ.0`（`v0.1.0` なら `0.1.0.0`）。全検証の成功後、所有者がレビューして `main` にマージする。
2. **対象を検証する。** レビュー済みの `main` 上で対象コミットを選び、その SHA に対する `push` の `Full verification` 成功を確認する。PR の結果は代用できず、タグの push では CI が起動しない。
3. **所有者がタグを作る。** 公開する版を決め、ソースの版番号、公開対象、既存タグとの重複、`git var GIT_COMMITTER_IDENT` の氏名・メールを確認する。完全な SHA を指定して注釈付きタグ `vメジャー.マイナー.パッチ` を作り、版と公開する変更点だけを記す。
4. **そのタグだけを push する。** リモートで対象コミットを指すことを確認する。`v*` の作成は所有者限定で、更新・削除・再利用は禁止。修正は新版で公開する。

GitHub Release は任意。作成時は変更説明と GitHub のソースアーカイブだけを使う。[公開物の範囲](dependencies.md#ソース公開とローカルビルド)
