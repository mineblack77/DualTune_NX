# DualTune NX (v1.0.0)

**Nintendo Switch 向け デュアル同期再生対応 レトロゲーム音楽プレーヤー**  
*A Dual-Synchronized Retro Game Chiptune & Music Player for Nintendo Switch*

- **Version**: `v1.0.0`
- **Author (作者)**: **mineblack**
- **AI Programming Disclosure (AIコード生成表記)**: 本ソフトウェアのプログラムコードは **AI (Gemini 4 Argon / Hydrogen)** を用いて生成・最適化されています (*Programmed & generated using AI: Gemini 4 Argon / Hydrogen*).
- **Credits (使用ライブラリ・クレジット)**: **Game_Music_Emu**, **VGMPlay** (MAME Sound Cores), **libmpg123**, **libnx**, **SDL2 / SDL2_ttf**, **nx-hbloader / NTON**

---

## 概要 (Overview)

**DualTune NX** は、Nintendo Switch (Homebrew / CFW) 上で動作するレトロゲーム音楽（チップチューン）およびオーディオプレーヤーです。  
最大の特徴は、**2つの音源ファイルをサンプル単位（48kHz 32-bit Float）で完全同期ミキシング再生する「Dual Sync 再生エンジン」** と、音源チップの内部ハードウェアレジスタから直接音程・音量を抽出して描画する **60fps リアルタイム・ピアノロール＆2048点FFTオーディオスペクトラム** です。

---

## 主な機能 (Key Features)

### 1. Dual Sync 同期再生エンジン (`*[1]*` + `*[2]*`)
- 同一フォルダ内に `[1]` と `[2]` を含むペアのファイル（例: `Track[1].nsf` と `Track[2].nsf`、`Stage1_[1].vgm` と `Stage1_[2].vgm`、`Song[1].mp3` と `Song[2].mp3`）が存在する場合、片方を選択するだけで自動的にペアを検出し、**サンプル精度の完全同期（Dual Sync）** で同時再生します。
- 1つのファイルでは表現しきれない拡張音源の掛け合わせ（例: `VRC6 + N163` や `FDS + VRC7`、メイン音源＋サブ音源パート分割データなど）を実機上でリアルタイムに合成して再生可能です。
- ファイルブラウザ上では `[1]` / `[2]` ペアが視認しやすい専用カラーでハイライト表示され、ヘッダーに **`DUAL SYNC`** バッジが点灯します。
- **MIXER タブ** または **SETTINGS タブ** から、`Part [1] Main Gain` と `Part [2] Sub Gain` の音量バランスを `0% 〜 150%` の範囲で個別に調整可能です。
- 設定画面から `Dual Sync Playback` を `OFF` に切り替えた場合は、再生中であっても即座に単体（シングル）再生へ切り替わります。

### 2. 対応フォーマットと対応音源チップ (Supported Formats & Sound Chips in v1.0.0)
`v1.0.0` では、ピアノロール表示とハードウェアレジスタ解析を高度に最適化した **NSF / NSFE**、**VGM / VGZ**、およびオーディオスペクトラム再生用の **MP3** に特化しています。

| フォーマット | 拡張子 | ピアノロール表示 | スペクトラム表示 | Dual同期再生 | 対応音源チップ・備考 |
| :--- | :--- | :---: | :---: | :---: | :--- |
| **NES / Famicom Music** | `.nsf`, `.nsfe` | 対応 | 対応 | 対応 | **2A03** (Pulse 1/2, Triangle, Noise, DPCM)<br>**Konami VRC6** (Pulse 1/2, Sawtooth)<br>**Konami VRC7** (FM 6ch)<br>**FDS** (Famicom Disk System Wavetable)<br>**MMC5** (Square 1/2, PCM)<br>**Namco 163 / N163** (最大8ch・4〜256サンプル全波形長対応)<br>**Sunsoft 5B / FME-7** (Tone A/B/C) |
| **Video Game Music** | `.vgm`, `.vgz` | 対応 | 対応 | 対応 | **YM2612 (OPN2)**, **SN76489 (DCSG)**, **YM2151 (OPM)**, **YM2413 (OPLL)**, **YM2203 (OPN)**, **YM2608 (OPNA)**, **YM2610 (OPNB)**, **YM3812 (OPL2)**, **YM3526 (OPL)**, **YMF262 (OPL3)**, **AY-3-8910**, **Game Boy DMG**, **NES APU**, **HuC6280 (PC Engine)**, **Pokey**, **QSound**, **Sega PCM**, **MultiPCM**, **OKIM6258 / OKIM6295**, **YMZ280B**, **K051649 (SCC)**, **K053260**, **C6280**, **RF5C68 / RF5C164**, **PWM**, **32X / Mega Drive / Arcade 各種VGM音源** |
| **MPEG-1/2 Audio Layer III** | `.mp3` | 非対応 (案内表示) | 対応 | 対応 | `libmpg123` による高速デコード＆48kHzリサンプリング。ピアノロール画面では非対応の旨を表示し、オーディオスペクトラムのみで動作します。 |

> **今後のロードマップ (Future Roadmap)**:  
> `v1.0.0` では NSF / VGM の再生精度・ピアノロール同期・60fps 描画の最適化に集中しています。`.spc` (SNES)、`.gbs` (Game Boy)、`.sap` (Atari)、`.hes` (PC Engine)、`.ay`、`.gym`、`.kss` などの他ハードウェア形式への本格的なピアノロール対応は今後のバージョンで順次拡張予定です。

---

### 3. リアルタイム 60fps ビジュアライザー (Real-Time 60fps Visualizers)
`X` ボタン（または画面タッチ、設定画面）で3種類の表示モードをいつでも切り替えられます。

1. **`SPECTRUM` (2048点 FFT オーディオスペクトラム)**
   - Switch CPU **Core 2** 専属の並列ワーカーによる **2048-point Radix-2 Float FFT**（Hann窓関数＋対数周波数ビン分割＋ピークホールド付き）。
   - バーの本数（`24 / 36 / 48 / 64 / 96` 本）、減衰速度（`SLOW / NORMAL / FAST`）、および **6種類のスペクトラム配色テーマ** を自由に変更可能です。
2. **`PIANO ROLL` (ハードウェアレジスタ直結ピアノロール)**
   - 各音源チップの周波数レジスタ・周期レジスタ・F-Number/Block・ノートON状態・エンベロープ/音量レジスタ（`0〜15`）を毎フレーム直接解析し、正確な音程（MIDIノート番号）へ変換して流れるノーツと鍵盤ハイライトを描画します。
   - **1楽器（1チャンネル）＝1固有カラー割り当て**: 2A03、VRC6、VRC7、FDS、MMC5、N163、Sunsoft 5B、YM2612、SN76489、YM2151 など全チャンネルに識別しやすい固有色を割り当て、Dual再生時の Part `[2]` 側には色相シフトを適用して見分けやすくしています。
   - **鍵盤数の切り替え**:
     - `4 Octaves (48 Keys)`: `C2 〜 B5`（鍵盤が大きく見やすいモード）
     - `6 Octaves (72 Keys)`: `C1 〜 B6`（標準モード）
     - `Full ~8 Octaves (88 Keys)`: `A0 〜 C8`（超高音〜重低音までカバーするフル88鍵モード）
   - **レジスタ音量連動エフェクト**:
     - `OFF (変化なし)`: 音量にかかわらず一定の見た目でノーツを描画
     - `Brightness (明るさ変化)`: レジスタ音量（`0〜15`）に応じてノーツの輝度・明度がリアルタイムに変化
     - `Opacity (透明度変化)`: レジスタ音量（`0〜15`）に応じてノーツの透明度（アルファ値）がリアルタイムに変化
     - 変化の深さも `LOW (弱) / MEDIUM (中) / HIGH (強)` の3段階から選択可能です。
3. **`COMBO` (スペクトラム＋ピアノロール重ね合わせ表示)**
   - 背景に半透明のFFTスペクトラム、前面にピアノロールを同時描画するハイブリッドモードです（MP3再生時は自動的にフル輝度のスペクトラム表示になります）。

---

### 4. 外観カスタマイズ：UIカラーテーマ＆スペクトラム配色 (Visual Customization)
好みに合わせてUI全体のスタイルとスペクトラムの配色を切り替えられます。

- **UIカラーテーマ (`UI Color Style`) — 全6種**:
  1. `Cyber Dark (サイバーダーク / 標準)` — ダークインディゴ＆ネオンシアン
  2. `Midnight Blue (ミッドナイトブルー)` — ディープオーシャンブルー＆アイスブルー
  3. `Retro Famicom (レトロ・ファミコン)` — クラシックなマルーン（えんじ色）＆ゴールド
  4. `Synthwave Purple (シンセウェーブ・紫)` — ネオンパープル＆ホットマゼンタ
  5. `Emerald Matrix (エメラルド・グリーン)` — ダークサイバーグリーン＆ミント
  6. `Graphite Mono (グラファイト・モノ)` — 落ち着いたチャコールグレー＆シルバー
- **オーディオスペクトラム配色 (`Audio Spectrum Color`) — 全6種**:
  1. `Rainbow (レインボー / 標準)`
  2. `Cyan / Ice Blue (シアン・ブルー)`
  3. `Neon Pink / Purple (ネオンピンク・紫)`
  4. `Emerald / Lime (エメラルド・ライム)`
  5. `Sunset / Gold (サンセット・ゴールド)`
  6. `Pure White / Silver (モノクロ・ホワイト)`
- **ピアノロール配色テーマ (`Piano Roll Color Theme`) — 全5種**:
  - `DEFAULT` / `NEON` / `RETRO` / `CYBER` / `PASTEL`

---

### 5. インタラクティブ・チャンネルミキサー (`MIXER` タブ)
- 再生中の全ハードウェアチャンネル（Dual再生時は `[1]` と `[2]` の全チャンネル合計）を一覧表示し、各チャンネルの **現在発音中のノート名・周波数 (`Hz`)・リアルタイム音量メーター** を確認できます。
- 任意のチャンネルを個別に **ミュート (`A` ボタン)** したり、**チャンネルごとの音量を `0% 〜 100%` (`← / →` ボタン)** でリアルタイムに調整して特定パートの耳コピやバランス調整が行えます。

---

### 6. Nintendo Switch 3コア並列アーキテクチャ (3-Core Switch Architecture)
Nintendo Switch の ARM Cortex-A57 マルチコアCPUとGPUを最大限に活用し、重い拡張音源のDual同時再生時でも **安定した 60.0 FPS** を維持します。

| Switch CPU コア | 担当スレッド・処理内容 |
| :---: | :--- |
| **Core 0** | メインスレッド：UI制御、入力処理、`SDL_RenderGeometry` による単一バッチGPU頂点レンダリング |
| **Core 1** | オーディオスレッド：48kHz デコード（GME / VGMPlay / libmpg123）、Dual Sync 32-bit Float ミキシング、チャンネルレジスタ抽出 |
| **Core 2** | ビジュアライザーFFTワーカー：2048点 Float Radix-2 FFT 演算およびスペクトラム減衰・ピークホールド計算 |

---

## 操作方法 (Controls)

| ボタン / スティック | 全タブ共通の操作 | `PLAYER` タブ | `MIXER` タブ | `SETTINGS` タブ |
| :--- | :--- | :--- | :--- | :--- |
| **`Y` ボタン (短押し)** | **一時停止 / 再生再開 (どこでも有効)** | 一時停止 / 再開（未再生時は選択曲を再生） | 一時停止 / 再開 | 一時停止 / 再開 |
| **`Y` ボタン (長押し)** | **現在の曲をアンロード (Hold Y to Unload)** | 曲のアンロード・停止 | 曲のアンロード・停止 | 曲のアンロード・停止 |
| **`A` ボタン** | — | フォルダを開く / 選択曲を再生（再生中の曲なら一時停止・再開） | 選択チャンネルのミュート切替（Part行では100%にリセット） | 設定値の変更 / 起動フォルダ指定 / 設定保存・初期化の実行 |
| **`B` ボタン (短押し)** | — | 親フォルダへ戻る | `PLAYER` タブへ戻る | `PLAYER` タブへ戻る |
| **`B` ボタン (1.2秒長押し)** | **アプリを終了 (Hold B to Exit)** | アプリを終了 | アプリを終了 | アプリを終了 |
| **`X` ボタン (短押し)** | **ビジュアライザー表示モード切替** (`SPECTRUM` ↔ `PIANO ROLL` ↔ `COMBO`) | 同左 | 同左 | 同左 |
| **`X` ボタン (長押し)** | **ビジュアライザー フルスクリーン表示切替** (`B` 短押し / `X` 長押しで解除) | 同左 | 同左 | 同左 |
| **`ZL` / `ZR` ボタン** | **タブ切替** (`PLAYER` ↔ `MIXER` ↔ `SETTINGS`) | 同左 | 同左 | 同左 |
| **`L` / `R` ボタン** | — | ファイル一覧のページスクロール | タブ切替 | タブ切替 |
| **`↑` / `↓` (十字キー / 左スティック)** | — | ファイル・フォルダ選択（押しっぱなしで高速移動） | チャンネル行の選択 | 設定項目の選択 |
| **`←` / `→` (十字キー / 左スティック)** | — | 同一ファイル内のサブトラック切替 (`TR 01/xx`) | チャンネル音量 / Partゲインの増減 (`±5%`) | 設定値の変更 |
| **`-` / `+` ボタン** | **前のファイル / 次のファイルを再生** | 同左 | 同左 | 同左 |
| **右スティック `←` / `→`** | **5秒巻き戻し / 5秒早送り (`-5s / +5s` シーク)** | 同左 | 同左 | 同左 |
| **右スティック `↑` / `↓`** | マスター音量調整（※誤操作防止のため初期状態は `OFF`。設定で `ON` に変更可能） | 同左 | 同左 | 同左 |
| **右スティック押し込み (`R3` 短押し)** | システムデバッグオーバーレイ（FPS / CPU負荷 / 音源情報）の表示切替 | 同左 | 同左 | 同左 |
| **右スティック押し込み (`R3` 長押し)** | — | 選択中ファイルの削除（確認画面を表示） | — | — |
| **タッチスクリーン** | タブ切替、シークバーのタッチシーク | ファイル選択・再生、ビジュアライザー領域タッチで表示モード切替 | — | — |

---

## 設定項目一覧と設定保存の仕様 (`SETTINGS` タブ)

### 設定の保存 (`Save Settings`) と初期化 (`Reset Settings`) の仕様
- 設定ファイルは `sdmc:/switch/DualTune_NX/player_settings.cfg` に保存されます。
- **`Save Settings (設定を保存)`** で `A` ボタンを押すと、現在のすべての設定（言語、起動フォルダ、UIカラーテーマ、スペクトラム配色、音量、Dual設定など）が `player_settings.cfg` に書き込まれ、次回起動時にも維持されます。
- 一時的に設定を変更して試したあと、**`Save Settings` を押さずにアプリを終了した場合**は、次回起動時に前回保存した設定（一度も保存していない場合はデフォルト設定）で起動します。
- **`Reset Settings (設定を初期化)`** で `A` ボタンを押すと、`player_settings.cfg` が削除され、すべての設定が初期値（デフォルト）に戻ります。

### 設定項目一覧 (全24項目)
1. **表示言語 (`Language`)**: `EN (English)` / `JP (日本語)`
2. **起動時フォルダ (`Startup Folder`)**: `Auto Detect (自動検出)` / プリセット切替 / `A` ボタンで現在開いているフォルダを起動時のデフォルト階層に指定
3. **Dual 同期再生 (`Dual Sync Playback`)**: `ON (Standard Ver 1.0)` / `OFF`
4. **Rスティック音量操作 (`Right Stick Volume`)**: `OFF (初期値)` / `ON`
5. **ノーツ音量表現 (`Note Volume Visual`)**: `OFF (変化なし)` / `Brightness (明るさ変化)` / `Opacity (透明度変化)`
6. **音量変化の度合い (`Note Volume Effect Depth`)**: `LOW (弱)` / `MEDIUM (中)` / `HIGH (強)`
7. **音量感度レンジ (`Note Volume Range`)**: `0 - 15 (標準)` / `0 - 13 (13以上で最大)` / `0 - 10 (10以上で最大)`
8. **ピアノロール鍵盤数 (`Piano Roll Octaves`)**: `4 Octaves (48 Keys)` / `6 Octaves (72 Keys)` / `Full ~8 Octaves (88 Keys)`
9. **リージョンタイミング (`Region Timing`)**: `AUTO` / `NTSC (60Hz)` / `PAL (50Hz)`
10. **マスター音量 (`Master Volume`)**: `0% 〜 150%` (初期値 `80%`)
11. **Part [1] メイン音量 (`Part [1] Main Gain`)**: `0% 〜 150%` (初期値 `100%`)
12. **Part [2] サブ音量 (`Part [2] Sub Gain`)**: `0% 〜 150%` (初期値 `100%`)
13. **曲終了時に次へ自動再生 (`Auto-Next Track`)**: `OFF` / `ON`
14. **ループ再生時間 (`Loop Timeout`)**: `Infinite (0s / 無制限)` / `60s` / `120s` / `180s` / `240s` / `300s`
15. **ビジュアライザー表示 (`Visualizer Mode`)**: `SPECTRUM` / `PIANO ROLL` / `COMBO`
16. **スペクトラム本数 (`Spectrum Bars`)**: `24` / `36` / `48` / `64` / `96`
17. **スペクトラム減衰速度 (`Spectrum Falloff`)**: `SLOW` / `NORMAL` / `FAST`
18. **ピアノロール速度 (`Piano Roll Speed`)**: `SLOW` / `NORMAL` / `FAST` / `VERY FAST`
19. **ピアノロール配色テーマ (`Piano Roll Color Theme`)**: `DEFAULT` / `NEON` / `RETRO` / `CYBER` / `PASTEL`
20. **オーディオスペクトラム配色 (`Audio Spectrum Color`)**: `Rainbow` / `Cyan / Ice Blue` / `Neon Pink / Purple` / `Emerald / Lime` / `Sunset / Gold` / `Pure White / Silver`
21. **UIカラーテーマ (`UI Color Style`)**: `Cyber Dark` / `Midnight Blue` / `Retro Famicom` / `Synthwave Purple` / `Emerald Matrix` / `Graphite Mono`
22. **デバッグ情報表示 (`System Debug Overlay`)**: `OFF` / `ON` (`R3` 押し込みでも切替可)
23. **設定を保存 (`Save Settings`)**: `A` ボタンで `player_settings.cfg` に保存
24. **設定を初期化 (`Reset Settings`)**: `A` ボタンで初期値にリセット＆設定ファイル削除

---

## インストール・配置方法 (Installation)

### 1. 本体 (`DualTune_NX.nro`) の配置
SDカードの以下のパスに `DualTune_NX.nro` を配置してください。

```text
sdmc:/
 ├── switch/
 │    └── DualTune_NX/
 │         ├── DualTune_NX.nro        <-- アプリ本体 (必須)
 │         ├── player_settings.cfg    <-- 設定保存時に自動生成されます
 │         └── music/                 <-- 音楽フォルダ (任意)
 └── music/                           <-- またはSDルート直下の music フォルダ等
```

- Homebrew Menu (`hbmenu`) から直接 `DualTune NX` を起動できます。

### 2. ホームメニュー起動用フォワーダー (`DualTune_NX_Forwarder.nsp`) を使う場合
同梱の `DualTune_NX_Forwarder.nsp`（Title ID: `0100C5C013370000`）をお好みのNSPインストーラー（DBI、Goldleaf、Awoo Installer、Tinfoil 等）でインストールすると、Nintendo Switch のホーム画面から直接 **DualTune NX** をフルRAMモード（Applicationモード）で起動できます。

> **重要**: フォワーダーNSPは **`sdmc:/switch/DualTune_NX/DualTune_NX.nro`** を参照して起動します。フォワーダーを使用する場合は、必ず上記パスに `DualTune_NX.nro` を配置してください。今後のアップデート時もファイル名 `DualTune_NX.nro` は固定されるため、NROファイルを上書きするだけでフォワーダーの再インストールなしに更新できます。

---

## ビルド方法 (Build Instructions)

### 必要環境 (Prerequisites)
- **devkitPro** (`devkitA64` + `libnx`)
- Switch Portlibs (`switch-sdl2`, `switch-sdl2_ttf`, `switch-mpg123`, `switch-freetype`, `switch-zlib`, `switch-bzip2`, `switch-libpng`, `switch-mesa`, `switch-libdrm_nouveau`)

```bash
# devkitPro パッケージのインストール例
sudo dkp-pacman -S switch-dev switch-sdl2 switch-sdl2_ttf switch-mpg123 switch-freetype switch-zlib

# ビルド実行
export DEVKITPRO=/opt/devkitpro
make clean
make -j8
```

ビルドが成功すると、プロジェクトルートに **`DualTune_NX.nro`** が生成されます。

---

## クレジット・謝辞・表記 (Author, Credits & AI Disclosure)

- **Author (作者)**: **mineblack**
- **AI Code Generation (AIコード生成)**:  
  本アプリケーションのソースコード設計・実装・最適化・UI/ビジュアライザー構築は **AI (Gemini 4 Argon / Hydrogen)** を使用して生成されています。
- **Sound Emulation & Audio Libraries (クレジット)**:
  - **[Game_Music_Emu (GME)](https://bitbucket.org/mpyne/game-music-emu/)**: Shay Green (Blargg) & contributors — NES (`2A03`), `VRC6`, `VRC7` (`emu2413`), `FDS`, `MMC5`, `Namco 163 (N163)`, `Sunsoft 5B` エミュレーションコア（N163 6-bit 全波形長 `4〜256` サンプル対応修正を含む）
  - **[VGMPlay / libvgm](https://github.com/vgmrips/vgmplay)**: Valley Bell, MAME Team & contributors — 多彩なアーケード・コンシューマ機向け VGM/VGZ サウンドチップエミュレーションコア
  - **[libmpg123](https://www.mpg123.de/)**: Michael Hipp, Thomas Orgis & contributors — 高速 MP3 デコードライブラリ
  - **[libnx](https://github.com/switchbrew/libnx)**: SwitchBrew Team — Nintendo Switch Homebrew 開発ライブラリ
  - **[SDL2 / SDL2_ttf](https://www.libsdl.org/)**: Sam Lantinga & contributors — GPUバッチレンダリングおよびUTF-8日本語フォント描画
