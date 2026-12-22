# 《TRON 2.0》简体中文汉化

《电子世界争霸战 2.0》（TRON 2.0，2003）PC 版的简体中文汉化工程，以社区现代化补丁 [Killer App Mod](https://www.moddb.com/mods/killer-app) 1.1b 为基础。

> [!NOTE]
> 工程还在制作中，没有可安装的版本。目前完成的是显示中文所需的程序、字体和打包工具，译文正在进行。

## 做法

- 原版引擎按单字节处理文本，也只在空格处换行。这里用一个替换用的 `CRES.DLL` 承载译文，并在内存里让引擎接受 GB2312 双字节文本、按中文规则换行。游戏的可执行文件不改动。
- 字体重新生成：西文字宽与原版一致，中文使用思源黑体（Noto Sans CJK SC），字形按两倍精度存放。
- 全部内容打包成一个 `gamep6.rez`，替换补丁自带的同名文件。

细节见[技术说明](TECHNICAL.md)。

## 从源码构建

需要 Windows、Python 3.12 以上、Visual Studio 2022 的 x86 C++ 工具。

```powershell
python -m pip install -r requirements.txt
pwsh -File tools/build_dll.ps1
```

`build/bin/engine_host.exe` 用游戏自己的排版代码离线检查 DLL 和字体，不会启动游戏。

## 许可

代码与文档采用 [MIT](LICENSE)，译文采用 [CC BY-SA 4.0](LICENSE-translations.md)。仓库不包含原版游戏文件和英文原文。
