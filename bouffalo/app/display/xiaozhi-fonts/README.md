# xiaozhi-fonts

这部分使用 [78/xiaozhi-fonts](https://github.com/78/xiaozhi-fonts/tree/d45dbc64052d57048f20ab1770074172ce9eb53b) 中与本板相关的源文件。文件按上游相对路径保存。下载时按该提交的 Git blob ID 逐个核对。CMake 直接编译本地文件，无联网下载步骤。

- `src/material_symbols.c`、`src/noto_emoji.c` 和对应的头文件提供上游名称映射。
- Material Symbols 20、30 像素及 Noto Emoji 30 像素用于状态栏、图标和表情回退。另见 [Material Symbols](https://github.com/google/material-design-icons)、[Noto Emoji](https://github.com/googlefonts/noto-emoji)、[Apache 2.0](../emoji/LICENSE-Apache-2.0.txt) 和 [OFL](../fonts/OFL.txt)。
- `src/cbin_font.c` 提供与原版 LvglImage、LvglFont 配套的二进制资源接口。当前固件使用本地内置资源。
