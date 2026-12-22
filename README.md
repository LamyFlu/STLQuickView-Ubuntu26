# STL Quick View for Ubuntu

[English](#english)

輕巧、開啟快速的 3D 模型檢視器，支援 STL、3MF、OBJ 和 PLY。這是 [STL Quick View](https://github.com/LamyFlu/STLQuickView) 的 Ubuntu 版本，版本號與 Windows 版一致。

適用於 Ubuntu 26.04 以上，原生支援 Wayland，介面提供繁體中文與英文。

![STL Quick View 深色主題](docs/images/viewer-dark.png)

## 主要功能

- **快速檢視模型**：拖入檔案或按 `Ctrl+O` 開啟。多物件的檔案可在左側清單逐一查看，底部會顯示尺寸與三角面數。
- **模型顏色**：支援 3MF、STL、OBJ、PLY 內含的顏色，按下「載入顏色」時才讀取，也可在設定中指定自動載入的格式。
- **介面主題**：自動（跟隨系統）、深色、淺色與自訂背景，切換時不會改變模型顏色。
- **檔案管理員縮圖**：在 GNOME「檔案」中直接顯示模型縮圖，3MF 會優先使用切片軟體存入的圖片。

![STL Quick View 淺色主題](docs/images/viewer-light.png)

## 操作方式

| 操作 | 方式 |
| --- | --- |
| 旋轉 | 按住左鍵拖曳 |
| 平移 | 按住右鍵或中鍵拖曳 |
| 縮放 | 滾輪 |
| 切換視角 | 點右上角的視角立方體 |
| 重設視角 | `Home` 或在模型上按兩下 |
| 座標軸／格線／透視 | `A`／`G`／`P` |

## 取得方式

本專案只提供原始碼，不提供編譯完成的安裝檔。程式使用 GTK 4、libadwaita 與 OpenGL，以 CMake 建置。

## English

STL Quick View for Ubuntu is a lightweight, fast viewer for STL, 3MF, OBJ and PLY models. It is the Ubuntu version of [STL Quick View](https://github.com/LamyFlu/STLQuickView) and shares its version number.

It runs natively on Wayland on Ubuntu 26.04 or later, in English and Traditional Chinese, and adds model thumbnails to GNOME Files.

- Drag a file into the window or press `Ctrl+O`. Left-drag to rotate, right- or middle-drag to pan, and scroll to zoom.
- Click **Load colors** to show colors stored in the file.
- Themes: Automatic (follow the system), Dark, Light and Custom.

This project is source only; no prebuilt packages are provided. It uses GTK 4, libadwaita and OpenGL, and builds with CMake.

## 授權

本專案採用 [MIT 授權](LICENSE)，第三方元件的授權見 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
