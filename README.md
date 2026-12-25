# 《电子世界争霸战 2.0》简体中文汉化补丁

《电子世界争霸战 2.0》（TRON 2.0，2003）PC 版的简体中文汉化，以插件形式装在社区现代化补丁 [Killer App Mod](https://tron.hirnschwund.net/) 1.1b 上。

> [!NOTE]
> 目前是 0.4.9 测试版。全部 29 个单人关卡已在实机上逐个载入检查，长时间的战斗和关卡中途的内容还没有看过。安装程序在 [Releases](https://github.com/jyh9521/TRON-2.0-CN/releases) 下载。文本逐条对照英文自查过一遍，还没有经人复核。已完成的检查见[验收记录](docs/ACCEPTANCE.md)。

## 安装

按顺序进行：

1. 从 Steam 安装游戏，启动一次原版，然后退出。
2. 关闭 Steam 客户端。
3. 安装非官方补丁 1.042。
4. 安装 Killer App Mod 1.1b，语言选英语。它会检查 1.042，没有装过就不能继续。
5. 从启动器进一次游戏，确认英文版正常，然后退出。
6. 运行汉化安装程序，确认游戏目录后点“安装”。它是单个文件，不需要另外安装运行库。窗口里分两行显示 1.042 和 Killer App Mod 的检测结果，缺少其中一个或装反了顺序时不能安装，并说明该怎么做。
7. 照常从 Steam 启动，在启动器里点“开始游戏”。

非官方补丁必须装在 Killer App Mod 之前，装好 Killer App Mod 后不要再装它。

Killer App Mod 的安装窗口如果在文件复制完后没有响应，先不要结束它。退出 Wallpaper Engine 后，安装会自行继续。

汉化对游戏目录的改动：

- `Custom\Mods\Retail` 里添加 `Tron2_zh-CN.rez` 和一份安装记录。
- 游戏目录里添加 `TRONC.dll`，并把 `TRON.exe`（启动器）引用的一个库名改成它，共 5 个字节。
- `Tron.chm` 和 `Multiplayer_Expansion_Patch_Help.chm`（启动器的帮助手册）换成中文版，英文原件改名为 `.chm.en` 留在旁边。
- 游戏不再以管理员身份运行，Steam 的 F12 截图和游戏内界面因此可以使用：`TronLauncher.exe` 里的权限要求改为普通权限，Killer App Mod 给 `TRON.exe` 和 `Lithtech.exe` 加的“以管理员身份运行”和 Windows XP 兼容模式被去掉。你自己设置的其他兼容性选项不变。如果普通权限不能写入游戏目录（例如光盘版装在 `Program Files` 里），这一项会跳过，游戏仍以管理员身份运行。

卸载时再次运行安装程序，点“卸载”，`TRON.exe`、`TronLauncher.exe`、兼容性设置和帮助手册会还原成原来的内容。如果用 Steam 验证过文件，启动器和手册会变回英文，再运行安装程序点“修复”。

## 汉化范围

- 界面、字幕、任务目标、帮助文件、游戏内邮件和致谢名单
- 启动器：按钮、页面标题、选项、说明和报错
- 两本帮助手册：全部页面、目录、索引和 11 张带文字的插图
- 带文字的图片：片头字幕、实验室屏幕和标牌、暂停画面、读取画面、提示图标，共 65 张，见[图片清单](docs/IMAGES.md)

另外修正了几处原版或补丁的问题：宽屏下进入游戏内的“显示”选项会把分辨率改成 640×480；高刷新率屏幕上遇到敌人时卡顿，默认限制为 99 帧，可在启动器“选项”的命令行里用 `+MaxFPS 144` 之类的参数改成别的数值（引擎自带的限制运行一两分钟后就会失效，0.4.4 换成了自己的计时）；退出游戏时引擎崩溃；按下某个普通按键（例如蹲下）时 Steam 误截图；对白字幕不居中；宽屏下连续出现的顶部消息超出画面；高分辨率下提示图标、生命和能量、武器、权限、数字选项等按固定像素绘制的界面过小，现在以 1280×720 为基准随画面等比例放大。

单人关卡里的一些小错误也修正了，难度和补丁的文件都不变：

- 出口端口、登上传输机的完成消息会显示出来，漏发的 2 点构建点数会补上
- 开关、升降台和部分出口端口补上缺失的音效
- “主能源管线”限时失败时说明原因
- “艾伦的台式电脑”里那个用不了的 I/O 节点，会提示该用哪一个；“能源聚能环”的一块标牌改为正确的文字
- “战斗训练竞技场”的存档终端不再提前给出光网基元

改动在进入关卡时生效。存档里正在进行的那一关保持原样，进入下一关后生效。

另外修了原版引擎的两处毛病，它们会让游戏在载入关卡时出错或卡住：读取画面的动画和游戏画面改成轮流绘制；关卡结束时，音乐文件要等系统的音乐线程用完才回收。读取画面的动画照常播放。

语音保持英文。模组管理器、独立服务器程序和引擎启动失败时的报错仍是英文，其余见[已知问题](docs/KNOWN_ISSUES.md)。

只支持 Steam 版加 Killer App Mod 1.1b。其他版本没有测试，安装程序会拒绝不认识的 `Lithtech.exe`；`TRON.exe` 不认识时只汉化游戏，不动启动器；帮助手册内容不认识时也保持原样。

## 做法

- 原版引擎按单字节处理文本，也只在空格处换行。这里用一个替换用的 `CRES.DLL` 承载译文，并在内存里让引擎接受 GB2312 双字节文本、按中文规则换行：不拆开词语，末行不只剩一两个字。`Lithtech.exe` 不改动。
- 字体重新生成：西文字宽与原版一致，中文使用霞鹜漫黑，笔画和原版的 Tw Cen MT 一样粗细均匀、转角圆润，字形按两倍精度存放。
- 图片由脚本从本机的游戏文件重画：先抠掉英文、补回底图，再按原字的风格选字体，配上同样的颜色、描边和光晕。仓库里只有译文和位置。
- 启动器由 `TRONC.dll` 在显示时换成中文，程序自己的英文文本和逻辑不变。
- 帮助手册从本机的英文手册生成，页面结构和链接不变。
- 游戏内容打包成一个独立的 `Tron2_zh-CN.rez`。

细节见[技术说明](TECHNICAL.md)。

## 从源码构建

需要 Windows、Python 3.12 以上、Visual Studio 2022 的 x86 C++ 工具。

```powershell
python -m pip install -r requirements.txt
pwsh -File tools/build_dll.ps1
python tools/fonts.py
python tools/images.py --game <游戏目录> --mod-files <补丁安装程序解出的 Retail/REZ>
python tools/build.py --game <游戏目录> --mod <gamep6.REZ>
python tools/launcher.py --exe <游戏目录>/TRON.exe --mfc <游戏目录>/MFC42.DLL
python tools/manual.py --game <游戏目录>
python tools/manual_art.py
python tools/manual.py --game <游戏目录>
python tools/build_installer.py --version 0.4.9 --engine <补丁的 Lithtech.exe> --launcher <游戏目录>/TRON.exe --game <游戏目录>
```

输入文件的来源和 SHA-256 见 [inputs.json](inputs.json)，`gamep6.REZ` 用补丁安装程序里的英语 16:9 版本。字体从 Google Fonts 下载。安装程序的标题写在 `tools/build_installer.py` 开头的 `TITLE`。插件生成在 `build/addon`，启动器组件生成在 `build/launcher`，安装程序生成在 `dist`。`manual.py` 第一次运行时解开英文手册，画好插图后再运行一次。译文改动后要运行 `tools/words.py` 更新词语边界。

译文在 [strings.json](locales/zh-CN/strings.json)、[launcher.json](locales/zh-CN/launcher.json) 和 [manual.json](locales/zh-CN/manual.json)。译名和出处见[名词表](locales/zh-CN/GLOSSARY.md)，写法见[翻译约定](locales/zh-CN/STYLE.md)。

## 许可

代码与文档采用 [MIT](LICENSE)，译文采用 [CC BY-SA 4.0](LICENSE-translations.md)。仓库不包含原版游戏文件和英文原文。第三方内容见[第三方说明](THIRD_PARTY.md)。
