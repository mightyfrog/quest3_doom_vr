[English](README.md) | 日本語

# Quest 3 Doom VR (OpenXR Native Port)

Meta Quest 3 / 3S / 2 / Pro 向けの **ネイティブ OpenXR + OpenGL ES 3.0 フル6DoF VR Doom 移植** です。
id Software の Doom エンジンコア (`doomgeneric`) をベースに、WAD マップのリアルタイム立体視 3D レンダリング、Touch Plus コントローラーでの独立 3D 照準＆射撃、ハプティクス振動、OpenSL ES ステレオ効果音＋MUS BGM シンセサイザーを実装しています。

## 主な特徴

- **フル 6DoF 立体視 VR**: OpenXR 1.1 (`XR_KHR_opengl_es_enable`, 90Hz リクエスト対応) による左右独立プロジェクション立体視レンダリング。
- **本家 Doom エンジン完全動作**: WAD のマップ構造・ドア・リフト・クラッシャー・敵 AI・アニメーションテクスチャ・ステータスバー・セーブをネイティブ C エンジンで実行。
- **独立 6DoF コントローラー照準 & 3D 武器**:
  - 右 Touch コントローラーの向き（水平角＋仰角）で独立エイム＆射撃。
  - 読み込み中の WAD（Freedoom / Doom / Doom II 等）本物の武器スプライト（発砲・リロード・切替アニメーション・マズルフラッシュ含む）をリアルタイムに 3D ボクセル立体化し、右コントローラーに保持。遠距離武器には赤いレーザーサイトを描画。
  - 発砲時・被弾時の Touch コントローラーハプティクス振動に対応。
- **左手フローティング HUD**: プレイ中は左コントローラーの位置に Doom のステータスバー（HP・アーマー・弾薬・鍵・Doomguy の顔）を表示。
- **オーディオ**: OpenSL ES 16ch ステレオミキサー（WAD 内 `DS*` 効果音）＋ 軽量 Doom `MUS` BGM シンセサイザー内蔵。
- **Freedoom 同梱 & 手持ち WAD 差し替え対応**: オープンソース互換 WAD (`freedoom1.wad`) を同梱済み。手持ちの `doom.wad` / `doom2.wad` / `doom1.wad` も `adb push` 1行で差し替え可能。

## 操作方法 (Meta Quest Touch / Touch Plus)

### 3D プレイ中
| 入力 | 操作 |
|---|---|
| **左スティック** | 頭（HMD）の向き基準のスムーズ移動 / ストレイフ |
| **右スティック (左右)** | スムーズターン（倒しっぱなしで連続回転） |
| **右トリガー** | 射撃（右コントローラーのレーザー方向に発射） |
| **左トリガー** | ダッシュ (Run) |
| **A ボタン** | Use（ドア開閉・スイッチ操作） |
| **B ボタン** | オートマップ切替 |
| **X / Y ボタン (または左右グリップ)** | 前の武器 / 次の武器へ切替 |
| **左メニューボタン** | Doom メニュー開閉 (ESC) |

### タイトル画面・メニュー操作
| 入力 | 操作 |
|---|---|
| **左 / 右スティック** | カーソル移動 |
| **A ボタン / 右トリガー** | 決定 (Enter) |
| **B ボタン / 左メニューボタン** | 戻る / メニュー開閉 (ESC) |

## ビルド要件・手順

### 必要なツール
- **JDK**: 17〜21
- **Android SDK**: `compileSdk 35` (`platforms;android-35`)
- **Android NDK**: `27.3.13750724`
- **CMake**: `3.22.1`

### ビルド
環境変数 `ANDROID_HOME`（またはプロジェクト直下の `local.properties` に `sdk.dir=...`）を設定したうえで実行してください:

**Windows (PowerShell):**
```powershell
.\gradlew.bat assembleDebug
```

**macOS / Linux:**
```bash
./gradlew assembleDebug
```

出力 APK: `app/build/outputs/apk/debug/app-debug.apk`

## Meta Quest 3 へのインストール手順

1. Meta Quest 3 を開発者モードにし、USB-C で PC と接続します。
2. ビルド済み APK をインストールします:
   ```powershell
   adb install -r app/build/outputs/apk/debug/app-debug.apk
   ```
3. Quest 3 のアプリライブラリ → フィルタから **「提供元不明 (Unknown Sources)」** を開き、**Doom VR (Quest 3)** を起動します。

## 手持ちの WAD (`doom.wad` / `doom2.wad` 等) への差し替え

以下のコマンドで Quest 3 のアプリ専用フォルダへ WAD ファイルを配置すると、次回起動時から自動的にそちらが優先ロードされます（権限ポップアップ不要）:

```powershell
adb shell mkdir -p /sdcard/Android/data/org.mightyfrog.android.doom/files
adb push doom.wad /sdcard/Android/data/org.mightyfrog.android.doom/files/doom.wad
```

対応ファイル名（優先順）: `doom.wad`, `doom2.wad`, `plutonia.wad`, `tnt.wad`, `doom1.wad`, `freedoom2.wad`, `freedoom1.wad`

## ライセンス

- エンジン本体（`doomgeneric` 派生）は **GNU General Public License v2.0 (GPL-2.0)** でライセンスされます。詳細は [LICENSE](LICENSE) を参照してください。
- 同梱アセット（Freedoom `freedoom1.wad`）および依存ライブラリのライセンス一覧は [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md) を参照してください。
