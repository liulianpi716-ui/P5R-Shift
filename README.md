# P5R-Shift

面向 Android ARM64 的《女神异闻录 5 皇家版》非官方运行环境。本分支在中文启动器上继续维护画面、触控布局和输入提示。

[下载最新版 APK](https://github.com/liulianpi716-ui/P5R-Shift/releases/latest/download/P5R-Shift.apk) · [发布页与校验值](https://github.com/liulianpi716-ui/P5R-Shift/releases/latest) · [构建说明](BUILDING.md)

**本项目只提供 P5RP 安卓运行环境和源码，不提供游戏本体、游戏密钥、固件或下载渠道。** 请自行准备有权使用的 Switch 版《女神异闻录 5 皇家版》1.0.0 数据和所需密钥。安装 APK 后仍需准备游戏数据。

## 0.5.50

GitHub 项目名为 P5R-Shift，安装后桌面仍显示 P5RP。使用本仓库 0.5.34 的用户可直接覆盖升级。

- 游戏内设置新增作弊栏。开启作弊模式后，可以在「功能」中直接输入游戏速度、经验、伤害和防御倍率，支持小数。
- 游戏速度最高 10×，其余三项最高 9999×。退出游戏后，倍率恢复默认。建议先备份存档。
- 触屏与轮盘的视角灵敏度分开设置。选择触屏控制时，轮盘视角灵敏度自动变灰。
- 新增 90 和 120 帧选项，实际帧率取决于设备和场景。

## 0.5.34 有什么新变化

桌面名称和图标恢复为 P5RP。此前从本仓库安装的 0.5.32 和 0.5.33 可以直接覆盖更新。为兼容旧版的应用内更新，仓库地址和下载文件名保留 P5R-Shift。不同包名的 P5RP 各自保存数据，安装前请核对来源。

## 0.5.33 的移动轮盘和窗口改进

在「控制 → 编辑布局 → 移动轮盘」中调整摇杆位置、响应区域、推满行程和显示方式。新版也改进了触屏轻点与拖动的识别，以及 Android 窗口失效后的画面恢复处理。[查看更新记录和布局兼容说明](CHANGELOG.md)

## 主要功能

- 画面支持从 360P 到 4K 的多个档位，提供锐化、抗锯齿、宽屏和性能选项。新安装默认 1080P、CAS 强锐化和 60 FPS 上限。实际帧率和可用分辨率取决于设备。
- 触屏预设包括 Xbox、Switch、PS4、PS5 和键盘。新安装默认 Xbox。自定义布局首次显示 Xbox 提示，按下虚拟键或使用外设后跟随输入来源。
- 布局编辑器支持跨设备混搭、重复按键、分组拖动、坐标微调、大小和透明度调整。可另存、重命名和导入导出布局。
- 触点按起始位置区分按键和视角拖动。游戏内键盘映射与虚拟按键排列可分别调整。

## 快速开始

1. 下载发布页中的 P5R-Shift.apk 安装，或按 [构建说明](BUILDING.md) 自行构建。自行构建时请妥善保管签名密钥。不同签名的安装包不能直接相互覆盖，切换前请备份存档。
2. 打开启动器，按文件页的引导在本机准备游戏数据。已有配置会保留，新安装才使用本分支的预设。
3. 在「控制 → 编辑布局」选择预设或创建自定义布局。拖动组中央的加号可移动整组。点选大小、透明度、X 或 Y 后，红色减号和加号微调当前数值。再次点选该项恢复位置移动。

默认显示帧率。支持本地调试日志的构建默认开启日志，可在文件页关闭。反馈问题时请提供版本、重现步骤和经过脱敏的必要日志片段。

## 源码导航

| 目录 | 内容 |
| --- | --- |
| [games/p5r](games/p5r) | 游戏适配、启动器、布局编辑器与控制图标 |
| [runtime](runtime) | 运行时、输入处理与图形后端 |
| [android](android) | Android 打包和数据导入组件 |
| [tools](tools) | 着色器、构建辅助和分析工具 |
| [tests](tests) | 布局、输入映射和显示设置等检查 |

## 许可与鸣谢

本项目延续上游的 [MIT 许可](LICENSE)。第三方组件见 [第三方声明](THIRD_PARTY_NOTICES.md) 和各组件目录中的许可。按键图标使用 [Kenney Input Prompts](games/p5r/assets/controls/LICENSE.txt)（CC0）。游戏及商标归各自权利人所有。

- [BelmanteGu](https://github.com/SwitchGamesRecomp) 和 [Brandon04Gonzalez](https://github.com/Brandon04Gonzalez/p5r-android) 提供运行时和 Android 移植基础。
- [Chakeyy](https://github.com/Chakeyy/p5r-android) 提供启动器重制基础。
- [synndras](https://github.com/synndras/P5R-Android-Plus) 维护上游整合分支。
- [qwqqvq123456](https://github.com/qwqqvq123456/P5R-Android-Plus) 提供本项目采用的中文分支与触屏震动支持。

本分支由 [@liulianpi716-ui](https://github.com/liulianpi716-ui) 维护。
