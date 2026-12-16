# 第三方组件

FCC 自有代码采用 [GPL-3.0-only](LICENSE)。这里列出 C++ 构建使用的第三方组件。[依赖清单](cmake/Dependencies.cmake)包含下载地址和 SHA-256。构建时一并取得第三方许可，生成的程序可以离线显示完整文本。

| 组件 | 用途 | 许可及作者 |
| --- | --- | --- |
| [cpp-httplib 0.70.0](https://github.com/yhirose/cpp-httplib/tree/v0.70.0) | 本机 HTTP 接口 | [MIT](https://github.com/yhirose/cpp-httplib/blob/v0.70.0/LICENSE) · yhirose |
| [nlohmann/json 3.12.0](https://github.com/nlohmann/json/tree/v3.12.0) | 交换格式与序列化 | [MIT](https://github.com/nlohmann/json/blob/v3.12.0/LICENSE.MIT) · Niels Lohmann |
| [zlib 1.4](https://zlib.net/) | 蓝图与传输数据压缩 | [zlib](https://github.com/madler/zlib/blob/v1.4/LICENSE) · Jean-loup Gailly 和 Mark Adler |

`win-x64` 预设使用本机 NVIDIA CUDA Toolkit 编译内核并链接静态 CUDA Runtime。CUDA 工具和运行库由 NVIDIA 提供，适用随 Toolkit 提供的许可。仓库不含 SDK 或预编译的 NVIDIA 库。`cpu-dev` 不使用 CUDA。

```powershell
.\FactoryCC.exe --licenses
```

Factorio、Factory Planner 和 Bob's Adjustable Inserters 由用户另行安装。仓库中的设备目录是编译器使用的原型参数。游戏文件、其他模组的源码、存档和玩家蓝图书都不随本项目分发。
