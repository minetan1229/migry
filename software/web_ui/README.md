# migry v6.0 Local Web UI（オフライン PWA）

`migry v6.0` 本体のローカル Wi-Fi AP（`migry-ap`）上で動作する、外部 CDN 依存ゼロのスタンドアロン PWA エディタです。スマートフォン・タブレット・PC のブラウザから 3 チャンネル独立ミキサー、NAM/IR ロード、4 段 FX、8 フットスイッチ、20 Hz リアルタイムメーターおよびクロマチックチューナーを操作できます。

## 接続手順

1. 本体の無線 3 段スイッチを **Wi-Fi** 側に切り替えます。
2. スマートフォンまたは PC で Wi-Fi AP `migry-ap` に接続します。
3. ブラウザで以下のいずれかの URL を開きます。
   - mDNS 対応端末（iOS / macOS / Windows 10 以降 / Android 12 以降）: `http://migry.local`
   - IP 直接指定（全端末対応）: `http://192.168.4.1`

## ホーム画面への追加（オフライン PWA インストール）

初回アクセス時に Service Worker（`sw.js`）が UI アセット一式を端末内へキャッシュするため、以降は高速起動できます。

- **iOS / iPadOS（Safari）**: 共有ボタン →「ホーム画面に追加」をタップ。
- **Android（Chrome）**: 右上メニュー →「アプリをインストール」または「ホーム画面に追加」をタップ。
- **PC（Chrome / Edge）**: アドレスバー右端のインストールアイコンをクリック。

※ ローカル HTTP 環境では一部ブラウザで Service Worker 登録が制限される場合がありますが、その場合も通常 Web アプリとして全機能を利用できます。

## スタンドアロン・デモモード（本体未接続でのプレビュー）

`software/web_ui/index.html` をそのままブラウザで開く（`file://`）か、バックエンド（`migry-ctrl`）に到達できない環境で開くと、自動的に **DEMO モード** に切り替わります。

- 20 Hz 擬似メーターおよびチューナー動作
- プリセット切替・名前変更・保存（メモリ内シミュレーション）
- 全パラメータ・フットスイッチ・`.nam` / `.wav` アップロード UI の動作確認

## 準拠プロトコル

`docs/PROTOCOL.md`（v6.0-rev1）の以下エンドポイント・メッセージに完全準拠しています。

- **WebSocket** (`WS /ws`): `set_param`, `select_patch`, `toggle_sw`, `state_snapshot`, `meter`（20 Hz）, `error`
- **REST API**: `GET /api/presets`, `POST /api/presets/:id/save`, `POST /api/files/nam`, `POST /api/files/ir`
