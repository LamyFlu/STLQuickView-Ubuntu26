# STL Quick View for Ubuntu

STL Quick View 的 Ubuntu 26.04 版本。以 GTK 4 與 libadwaita 撰寫，原生支援 Wayland，並為 GNOME 檔案管理員提供模型縮圖。

Ubuntu 26.04 port of STL Quick View, built with GTK 4 and libadwaita. Runs natively on Wayland and adds model thumbnails to GNOME Files.

## 功能 / Features

- 開啟 STL、3MF、OBJ、PLY；支援 3MF、OBJ、PLY 與彩色 STL 的顏色
- OpenGL 3.3 硬體加速，無 GPU 時改用軟體繪製
- 視角方塊、座標軸、格線、透視與正交切換
- 深色、淺色、自動與自訂背景主題
- 繁體中文與英文介面
- 檔案管理員縮圖：3MF 使用切片軟體內嵌的預覽圖，其他格式即時繪製

## 建置 / Build

```sh
sudo apt install build-essential cmake pkg-config python3 libgtk-4-dev libadwaita-1-dev libepoxy-dev libgdk-pixbuf-2.0-dev
cmake -S . -B build
cmake --build build -j
./build/stlquickview model.stl
```

## 安裝 / Install

```sh
cmake --build build --target package
sudo apt install ./build/stlquickview_*.deb
```

安裝後請登出再登入，或執行 `nautilus -q`，讓縮圖生效。已產生過的縮圖快取位於 `~/.cache/thumbnails`。

Log out and back in, or run `nautilus -q`, for thumbnails to take effect.

## 設定 / Settings

設定儲存於 `~/.config/stlquickview/settings.ini`。環境變數 `STLQV_LANGUAGE=en` 或 `zh` 可暫時指定介面語言。

## 授權 / License

MIT。第三方元件請參閱 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
