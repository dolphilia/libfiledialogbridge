# libfiledialogbridge

既存の GUI ウィンドウを親として OS の「開く」「保存」ダイアログを表示し、選択結果を非同期で返す C ライブラリです。開く操作では単一・複数ファイルを選択できます。保存先選択では上書き確認を各プラットフォームのダイアログに任せ、確定したパスを 1 件返します。ファイルの読み書きや文書への取り込みはホストが担当します。

リポジトリは [dolphilia/libfiledialogbridge](https://github.com/dolphilia/libfiledialogbridge) です。ビルドには CMake 3.21 以降と C17 に対応するコンパイラが必要です。共通ヘッダーは C99 と C++ から利用できます。

| プラットフォーム | 開始関数 | 追加要件 |
| --- | --- | --- |
| macOS 11 以降 | `filedialogbridge_macos_start` | Apple SDK、Objective-C |
| Windows 10 以降 | `filedialogbridge_windows_start` | Win32 デスクトップアプリ、Windows SDK または対応する MinGW-w64 |
| Linux | `filedialogbridge_linux_start` | GIO 2.58 以降と `pkg-config`。実行時はセッション D-Bus と FileChooser を提供する XDG Desktop Portal。CTest には `dbus-run-session` |

## ビルドとインストール

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --config Debug --parallel
ctest --test-dir build -C Debug --output-on-failure
cmake --install build --config Debug --prefix "$PWD/build/install"
```

通常は静的ライブラリをビルドします。`-DBUILD_SHARED_LIBS=ON` で共有ライブラリ、`-DBUILD_TESTING=OFF` でライブラリのテストなしの構成を選べます。macOS と Windows の CTest には GUI セッションが必要です。Linux の CTest は専用の D-Bus セッションに模擬ポータルを登録するので、GUI やシステムのポータルなしで実行できます。パッケージテストはライブラリを別のプレフィックスにインストールし、独立した CMake プロジェクトの C99 と C++ の実行ファイルをリンクして実行します。

ホストの `CMakeLists.txt` に次を追加します。構成時に必要に応じて `-DCMAKE_PREFIX_PATH=/path/to/install` を渡してください。

```cmake
find_package(filedialogbridge CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE filedialogbridge::filedialogbridge)
```

## macOS の組み込み例

共通の型は `<filedialogbridge/filedialogbridge.h>` にあります。`NSWindow` を渡す関数は `<filedialogbridge/macos.h>` にあり、ホストの `.m` または `.mm` から呼び出します。次の例では既存のウィンドウのボタン処理から `choose_project(window, &state)` を呼び、ホストが `state` を保持します。

```objective-c
#include <filedialogbridge/macos.h>
#include <stdio.h>

struct project_dialog {
    filedialogbridge_request *pending;
};

static void project_chosen(filedialogbridge_request *request,
                           const filedialogbridge_result *result,
                           void *userdata)
{
    struct project_dialog *state = userdata;
    state->pending = NULL;

    if (result->status == FILEDIALOGBRIDGE_SELECTED) {
        puts(result->paths[0]); /* ここで取り込むか、後で使うパスをコピーする。 */
    } else if (result->status == FILEDIALOGBRIDGE_FAILED) {
        fprintf(stderr, "%s\n", filedialogbridge_error_message(result->error));
    }
    filedialogbridge_destroy(request);
}

static void choose_project(NSWindow *window, struct project_dialog *state)
{
    if (state->pending) {
        return;
    }
    const char *extensions[] = {"pro"};
    const filedialogbridge_options options = {
        .kind = FILEDIALOGBRIDGE_OPEN,
        .title = "Open Project",
        .extensions = extensions,
        .extension_count = 1,
    };
    filedialogbridge_error error = filedialogbridge_macos_start(
        window, &options, project_chosen, state, &state->pending);
    if (error != FILEDIALOGBRIDGE_OK) {
        fprintf(stderr, "%s\n", filedialogbridge_error_message(error));
    }
}
```

`struct project_dialog state = {0};` で初期化します。ホストの状態を破棄する際は、先にメインスレッドで `filedialogbridge_destroy(state.pending)` を呼びます。保存先選択では `kind` を `FILEDIALOGBRIDGE_SAVE` にし、必要なら `default_filename` にパスを含まない既定名を指定します。初期フォルダは `initial_directory` に絶対パスを指定します。利用できないフォルダの扱いは AppKit に従います。

## スレッドと所有権

- 開始、取消し、破棄は、同じホスト UI スレッドで行います。ダイアログとコールバックにはホストのイベントループを使います。macOS では初期化済みの `NSApplication` のメインスレッドから、表示中の非最小化 `NSWindow` を渡します。
- 開始は結果を待たずに戻ります。親ごとに保留できる要求は 1 件です。拒否時にはエラーを返し、出力ハンドルを `NULL` にして、通知を行いません。
- 受理した要求のコールバックは開始関数が戻った後に UI スレッドで 1 回呼ばれます。取消しと OS の完了は先に確定した方が有効になり、確定済みの要求への取消しは効果を持ちません。macOS と Windows では親窓の破棄を監視し、Linux ではホストが親窓の破棄時に取消しまたは要求の破棄を行います。
- ホストは受理したハンドルを所有し、結果を受け取った後も含めて 1 回だけ破棄します。破棄はパネルを閉じ、まだ始まっていない通知を抑止します。コールバック内で自分の要求を破棄でき、コールバックから同じ表示中の親で次の要求を開始できます。
- 設定の文字列と拡張子配列は開始時に読み取り、パネルで使う値をコピーします。`userdata` は借用されます。コールバック中は有効に保ち、通知を抑止する場合は破棄から戻った後に解放できます。
- 結果、パス配列、各パス文字列はコールバック中だけ有効です。その中でハンドルを破棄した場合も、コールバックから戻るまでは結果を読めます。保持するパスはコピーしてください。パスは各 OS のネイティブ UTF-8 絶対パスです。

## Windows の組み込み

`<filedialogbridge/windows.h>` をインクルードし、上の組み込み例の開始行を `filedialogbridge_windows_start(hwnd, &options, project_chosen, state, &state->pending)` に置き換えます。`hwnd` は呼び出し元の UI スレッドが所有する表示中のトップレベルウィンドウです。ホストは `CoInitializeEx(NULL, COINIT_APARTMENTTHREADED)` などで COM STA を初期化し、通常の `GetMessage` と `DispatchMessage` のメッセージループを維持します。

ライブラリはメッセージをキューに入れてから戻り、後続のディスパッチで `IFileDialog::Show` を呼びます。表示中は COM のモーダルメッセージループが動きます。ホストからの取消しや親の破棄では `IFileDialog::Close` を使い、`Show` から戻った後に通知します。UI スレッドと COM アパートメントはダイアログの終了まで維持してください。複数選択では `IFileOpenDialog::GetResults` を使い、ファイルシステムの UTF-16 パスを UTF-8 に変換します。保存は `FOS_OVERWRITEPROMPT` を使います。 [Microsoft Learn](https://learn.microsoft.com/windows/win32/api/shobjidl_core/nf-shobjidl_core-ifiledialog-close)

## Linux の組み込み

`<filedialogbridge/linux.h>` をインクルードし、開始行を `filedialogbridge_linux_start(parent_id, &options, project_chosen, state, &state->pending)` に置き換えます。X11 では `snprintf(parent_id, sizeof(parent_id), "x11:%lx", xid)` のように最上位ウィンドウの XID を16進数で渡します。Wayland ではツールキットまたは `xdg_foreign` でトップレベルサーフェスをエクスポートし、得たハンドルに `wayland:` を付けます。ホストがエクスポートの寿命を管理します。 [XDG Desktop Portal のウィンドウ識別子](https://flatpak.github.io/xdg-desktop-portal/docs/window-identifiers.html)

ホストは開始時のスレッドデフォルト GLib メインコンテキストを同じ UI スレッドで回します。スレッドデフォルトがなければ、通常の GLib デフォルトコンテキストを使用します。独自のイベントループからは、このコンテキストを `g_main_context_iteration(context, FALSE)` で処理できます。親窓を閉じるときは `filedialogbridge_cancel` を呼び、通知が不要なら `filedialogbridge_destroy` を呼びます。ポータルへの要求が送信済みの場合は、`Request.Close` の処理が終わるまで同じ親のスロットを保持します。

ポータルの応答ではローカルの `file://` URI をデコードし、UTF-8 絶対パスとして返します。Flatpak では Document Portal が公開したパスをそのまま使用してください。初期フォルダはヒントで、拡張子フィルターの適用や保存ダイアログの動作はデスクトップのバックエンドに従います。ファイル形式は取り込み時にアプリ側で確認してください。 [XDG Desktop Portal の FileChooser](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.FileChooser.html)

## Windows・Linux の検証

| 環境 | 確認結果 |
| --- | --- |
| Windows 向け x64・ARM64 | 静的ライブラリ、DLL、テスト実行ファイルをクロスビルド。インストールしたパッケージを別の C99・C++ プロジェクトからリンク |
| Wine 10.0（Debian 13 ARM64、Xvfb） | Windows ARM64 の静的版・DLL 版で C99・C++ 利用例とテスト各 3 件が通過。表示前の破棄、表示中の取消し、同じ窓での再開始、親窓の閉鎖を確認 |
| Debian 13 ARM64 | 静的版・共有版の CTest が各 4 件通過。D-Bus で応答・取消し・遅延応答・サービス消失と、インストール後の C99・C++ 利用を検証 |
| XDG Desktop Portal 1.20.3 / GTK 1.15.3（Debian 13 ARM64） | X11（Xvfb）と Wayland（Sway）で実際の「開く」「保存」ダイアログの親子付け、およびホストからの取消しを確認 |

Windows 実機、GTK 以外のポータルバックエンド、および Linux の GUI でファイルを選択・上書き承認して返されるパスは未検証です。Linux の選択結果と URI 変換は D-Bus テストで検証しています。

## macOS の拡張子フィルター

`extensions` には `"wav"` や `".pro"` のような単一の拡張子を指定します。AppKit に渡す型は `UTType` の拡張子検索で得て、`allowedContentTypes` に設定します。AppKit は型の適合関係を使って選択可否や保存時の拡張子を決めます。検証環境では `.wav` はシステムの型に、`.pro` と `.sgp` は動的な型に解決され、アプリの `Info.plist` に型宣言を追加せずに選択できました。ホストが独自形式の永続的な型識別子も公開する場合は、Apple の型宣言の手順を参照してください。 [Apple Developer Documentation](https://developer.apple.com/documentation/UniformTypeIdentifiers/defining-file-and-data-types-for-your-app)

## macOS サンプルと検証

macOS 15.8.3（24H241、Apple Silicon）で検証しました。CTest は静的ライブラリ・共有ライブラリの構成で各 7 件通過しました。

```sh
fixture_root=$(mktemp -d "${TMPDIR:-/tmp}/filedialogbridge-gui.XXXXXX")
fixtures="$fixture_root/GUI Fixtures 日本語"
mkdir "$fixtures"
touch "$fixtures/波形 01.wav" "$fixtures/作品 02.pro" "$fixtures/スタイル 03.sgp" "$fixtures/対象外 04.txt"
printf 'existing fixture\n' > "$fixtures/既存 file.wav"
FILEDIALOGBRIDGE_SAMPLE_DIR="$fixtures" \
  ./build/filedialogbridge-example.app/Contents/MacOS/filedialogbridge-example
```

実機で確認した操作は次のとおりです。パネルの選択結果は親窓と端末に表示されます。

| 操作 | 確認結果 |
| --- | --- |
| Window A で `Open WAV` を開き、`Window` メニューで Window B を選び `Count Click` を押す | Window B のカウンターが増え、Window A に戻るとシートが開いたまま。WAV を選ぶと 1 件返る |
| `Open Multiple (WAV / PRO / SGP)` で WAV・PRO・SGP を Command キーで複数選択 | 指定した初期フォルダが開き、日本語と空白を含む 3 件の絶対パスが返る。対象外の TXT は無効 |
| `Save WAV` の既定名で保存し、上書き確認で `Replace` を押す | 標準の上書き確認が出て、既存 WAV のパスが 1 件返る |
| `Save PRO` の既定名で保存 | AppKit が `.pro` を補った確定パスが 1 件返る |
| シートで Esc を押す | 取消しが返り、親窓にフォーカスが復帰する |
| Window B の `Cancel Other Dialog` を押す | Window A の保存シートが上書き確認ごと閉じ、取消しが返る |
| シート表示中に Window B の `Close Other Window` を押す | 親の閉鎖でシートが閉じ、取消しが返る。`Show Other Window` で親を再表示すると再び開始できる |

macOS 15.8.3 以外の OS バージョンと Intel Mac での実行は未検証です。DirectMusic Producer への組み込みは別タスクです。
