# 《TRON 2.0》简体中文汉化

《电子世界争霸战 2.0》（TRON 2.0，2003）PC 版的简体中文汉化，以插件形式装在社区现代化补丁 [Killer App Mod](https://tron.hirnschwund.net/) 1.1b 上。

> [!NOTE]
> 目前是 0.1.1 测试版，还没有在游戏里实际运行过，也没有发布下载。文本逐条对照英文自查过一遍，还没有经人复核。已完成的检查见[验收记录](docs/ACCEPTANCE.md)。

## 安装

按顺序进行：

1. 从 Steam 安装游戏，启动一次原版，然后退出。
2. 关闭 Steam 客户端。
3. 安装非官方补丁 1.042。
4. 安装 Killer App Mod 1.1b，语言选英语。它会检查 1.042，没有装过就不能继续。
5. 从启动器进一次游戏，确认英文版正常，然后退出。
6. 运行汉化安装程序，确认游戏目录后点“安装”。
7. 照常从 Steam 启动，在启动器里开始游戏。

非官方补丁必须装在 Killer App Mod 之前，装好 Killer App Mod 后不要再装它。

Killer App Mod 的安装窗口如果在文件复制完后没有响应，先不要结束它。退出 Wallpaper Engine 后，安装会自行继续。

汉化只在 `Custom\Mods\Retail` 里添加 `Tron2_zh-CN.rez` 和一份安装记录，不改动游戏和补丁的任何文件。卸载时再次运行安装程序，点“卸载”。

## 汉化范围

- 界面、字幕、任务目标、帮助文件、游戏内邮件和致谢名单
- 带文字的图片：片头字幕、实验室屏幕和标牌、暂停画面、读取画面、提示图标，共 65 张，见[图片清单](docs/IMAGES.md)

语音保持英文。启动器、模组管理器和引擎启动失败时的报错仍是英文，其余见[已知问题](docs/KNOWN_ISSUES.md)。

只支持 Steam 版加 Killer App Mod 1.1b。其他版本没有测试，安装程序会拒绝不认识的 `Lithtech.exe`。

## 做法

- 原版引擎按单字节处理文本，也只在空格处换行。这里用一个替换用的 `CRES.DLL` 承载译文，并在内存里让引擎接受 GB2312 双字节文本、按中文规则换行。游戏的可执行文件不改动。
- 字体重新生成：西文字宽与原版一致，中文使用思源黑体（Noto Sans CJK SC），字形按两倍精度存放。
- 图片由脚本从本机的游戏文件重画，仓库里只有译文和位置。
- 全部内容打包成一个独立的 `Tron2_zh-CN.rez`。

细节见[技术说明](TECHNICAL.md)。

## 从源码构建

需要 Windows、Python 3.12 以上、Visual Studio 2022 的 x86 C++ 工具。

```powershell
python -m pip install -r requirements.txt
pwsh -File tools/build_dll.ps1
python tools/images.py --game <游戏目录> --mod-files <补丁安装程序解出的 Retail/REZ> --cjk-font <NotoSansCJK-Regular.ttc>
python tools/build.py --game <游戏目录> --mod <gamep6.REZ> --cjk-font <NotoSansCJK-Regular.ttc>
python tools/build_installer.py --version 0.1.1 --engine <补丁的 Lithtech.exe>
```

输入文件的来源和 SHA-256 见 [inputs.json](inputs.json)，`gamep6.REZ` 用补丁安装程序里的英语 16:9 版本。插件生成在 `build/addon`，安装程序生成在 `dist`。

译文在 [strings.json](locales/zh-CN/strings.json)，译名和写法见[翻译约定](locales/zh-CN/STYLE.md)。

## 许可

代码与文档采用 [MIT](LICENSE)，译文采用 [CC BY-SA 4.0](LICENSE-translations.md)。仓库不包含原版游戏文件和英文原文。第三方内容见[第三方说明](THIRD_PARTY.md)。
