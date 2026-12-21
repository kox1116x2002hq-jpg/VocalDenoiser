# Vocal Denoiser(ボーカル用ノイズ除去プラグイン)

ボーカルトラック専用のノイズ除去 VST3 プラグインです。C++20 / JUCE 8.0.12。

## 処理の流れ

入力 → 入力ゲイン → **デクリップ / クリック除去**(先読み) → **ローカット / 破裂音・風抑制** → **ハム・バズ除去** → **ハウリング抑制** → **広帯域ノイズ除去**(STFT) → Mix / Delta → 出力ゲイン

| モジュール | 対象(素材番号) | 追加レイテンシー(48 kHz) |
|---|---|---|
| デクリップ・クリック除去 | 01, 03, 04, 10 | 488 サンプル(約 10.2 ms)。どちらかが On のとき |
| ローカット・破裂音/風 | 02, 11 | 0 |
| ハム・バズ | 06, 07, 08 | 0 |
| ハウリング・トーン | 12, 13 | 0 |
| 広帯域ノイズ除去 | 05, 17, 18, 19 | Low 512 / Balanced 1024 / Quality 2048 サンプル。On のとき |

レイテンシーは有効なモジュールの合計をホストに報告します(DAW の遅延補正が効きます)。

## フォルダ構成

```
dsp/        JUCE に依存しない DSP ライブラリ(vd::Engine と各モジュール)
plugin/     JUCE のプラグイン外殻(パラメータ、状態保存、エディタ)
tools/      vd_process(WAV を一括処理する CLI)と評価スクリプト tools/eval/
tests/      DSP 単体テスト(vd_tests)
.github/    macOS(Universal)/ Windows のビルド・テスト・pluginval
```

## ビルド

```
git clone --depth 1 --branch 8.0.12 https://github.com/juce-framework/JUCE.git external/JUCE
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release            # macOS は -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" を追加
cmake --build build --config Release
ctest --test-dir build -C Release                         # DSP 単体テスト
```

VST3 は `build/plugin/VocalDenoiser_artefacts/Release/VST3/` に出力されます。
JUCE なしで DSP とツールだけビルドする場合は `-DVD_BUILD_PLUGIN=OFF`。

## CLI(オフライン処理)

```
vd_process in.wav out.wav denoiseOn=1 reductionDb=12 humOn=1 humBase=hz60
vd_process in.wav out.wav denoiseOn=1 noiseEstimation=learned --learn=1.0   # 先頭 1 秒でノイズを学習
```

パラメータ名は `dsp/include/vd/Params.h` のフィールド名です。出力はレイテンシー分を補正して入力と揃えます。

## 評価

```
python3 -I tools/eval/run_eval.py build/vd_process <ノイズ素材フォルダ> <出力フォルダ> [実録.wav ...]
```

声の代わりに合成音(`tools/eval/synth_voice.py`)を使っています。実際のドライなボーカル録音での評価に置き換える必要があります。

## 配布前に必要なこと

- `plugin/CMakeLists.txt` の COMPANY_NAME、BUNDLE_ID、PLUGIN_MANUFACTURER_CODE を正式なものに変更
- macOS: Apple Developer ID での署名と公証(notarization)
- JUCE 8 EULA(Starter)の条件確認
- AU / AAX: `VD_FORMATS` に追加。AAX は Avid の SDK と PACE 署名が別途必要
