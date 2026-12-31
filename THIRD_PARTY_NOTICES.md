# 第三方组件

FCC 自有代码采用 [GPL-3.0-only](LICENSE)。这里列出 C++ 构建使用的第三方组件。[依赖清单](cmake/Dependencies.cmake)包含下载地址和 SHA-256。构建时一并取得第三方许可，生成的程序可以离线显示完整文本。

| 组件 | 用途 | 许可及作者 |
| --- | --- | --- |
| [Fusion Pixel 12px Mono zh-Hans](https://github.com/TakWolf/fusion-pixel-font/releases/tag/2026.11.10) | 可选终端像素字体，随程序内置原始 TTF | [SIL OFL 1.1](https://openfontlicense.org/) · TakWolf。原包的字体及来源许可收录在 `--licenses` 和字体导出目录中。 |
| [FTXUI 6.1.9](https://github.com/ArthurSonzogni/FTXUI/tree/v6.1.9) | 交互式终端与鼠标操作 | [MIT](https://github.com/ArthurSonzogni/FTXUI/blob/v6.1.9/LICENSE) · Arthur Sonzogni |
| [HiGHS 1.11.0](https://github.com/ERGO-Code/HiGHS/tree/v1.11.0) | 求解制造、品质与回收的物料平衡 | [MIT](https://github.com/ERGO-Code/HiGHS/blob/v1.11.0/LICENSE.txt) · HiGHS |
| [cpp-httplib 0.70.0](https://github.com/yhirose/cpp-httplib/tree/v0.70.0) | 本机 HTTP 接口 | [MIT](https://github.com/yhirose/cpp-httplib/blob/v0.70.0/LICENSE) · yhirose |
| [nlohmann/json 3.12.0](https://github.com/nlohmann/json/tree/v3.12.0) | 交换格式与序列化 | [MIT](https://github.com/nlohmann/json/blob/v3.12.0/LICENSE.MIT) · Niels Lohmann |
| [PicoSHA2 1.0.1](https://github.com/okdshin/PicoSHA2/tree/v1.0.1) | 设计与布局 SHA-256 摘要 | [MIT](https://github.com/okdshin/PicoSHA2/blob/v1.0.1/LICENSE) · okdshin |
| [cppcodec 0.2](https://github.com/tplgy/cppcodec/tree/v0.2) | 蓝图与传输数据 Base64 编解码 | [MIT](https://github.com/tplgy/cppcodec/blob/v0.2/LICENSE) · Topology Inc.、Jakob Petsovits 等 |
| [zlib 1.4](https://zlib.net/) | 蓝图与传输数据压缩 | [zlib](https://github.com/madler/zlib/blob/v1.4/LICENSE) · Jean-loup Gailly 和 Mark Adler |

`win-x64` 预设使用本机 NVIDIA CUDA Toolkit 编译内核并链接静态 CUDA Runtime。CUDA 工具和运行库由 NVIDIA 提供，适用随 Toolkit 提供的许可。仓库不含 SDK 或预编译的 NVIDIA 库。`cpu-dev`、`linux-x64` 和 `macos-universal` 使用 CPU。Linux 的 GCC 构建静态链接 libstdc++ 和 libgcc，macOS 使用系统 libc++ 与 AppKit。三个平台均可使用后端的 `--licenses` 选项查看内置许可。

```powershell
.\FactoryCC.exe --licenses
```

Factorio、Factory Planner 和 Bob's Adjustable Inserters 由用户另行安装。仓库中的设备目录是编译器使用的原型参数。游戏文件、其他模组的源码、存档和玩家蓝图书都不随本项目分发。
