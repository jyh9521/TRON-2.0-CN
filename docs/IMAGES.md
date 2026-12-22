# 图片清单

看过全部界面图、补丁的图片、关卡引用的约 3400 张场景贴图，以及只有透明通道带内容的贴图。过场影片只有公司标志，没有文字。

## 已重画（65 张）

| 位置 | 张数 | 内容 |
|---|---|---|
| `INTROM01Y` 的 `M01Y_I`、`M01Y_V` 02、03、14、15、16 | 10 | 片头字幕：呈献、游戏制作、演员饰演的角色 |
| `ENCOMLAB/BASE/COMP_01` 到 `COMP_09`、`COMP_BLUE` | 10 | 实验室电脑屏幕 |
| `ENCOMLAB/BASE` 其他 | 12 | 电话、电力箱、接线板、白板、门边指示牌、储藏室、电梯按钮两张、水果箱两张、海报两张 |
| `EVILLAB/BASE` 的 `ZS-S003`、`ZS-C004` | 2 | 未来控制工业标牌、电源模块 |
| `SECURITYM07W/SYMBOLS` 的 `S04` 到 `S07`、`S71`、`S72` | 6 | 人员标识、升降机上下 |
| `INTERFACE/LOADING`、`INTERFACE/MENU/SPRTEX` | 17 | 读取画面 |
| `INTERFACE/PORTRAITS` | 4 | 帮助文件、升级、任务更新、子程序提示；重画为 4 倍分辨率 |
| `INTERFACE/HUD/HELPIMAGES` | 3 | 帮助文件插图 |
| `INTERFACE/PAUSE.PCX` | 1 | 暂停画面 |

每张都按原字的风格选字体：手写体、电脑终端、方块字、标牌黑体和衬线体分别对应不同的中文字体，见[第三方说明](../THIRD_PARTY.md)。

## 重制为高分辨率（272 张）

`INTERFACE/HUD` 里不带文字的界面贴图，包括生命和能量、武器、护甲、权限、子程序、准星、光轮和计分图标。画面和颜色不变，尺寸为原来的 4 倍，十张转向箭头为 2 倍，配合界面缩放使用。

## 启动器（62 张）

| 内容 | 张数 |
|---|---|
| 按钮的常态、高亮、按下和停用状态 | 58 |
| 高级选项、显示设置、细节设置、自定义四个页面 | 4 |

## 帮助手册（11 张）

| 文件 | 内容 |
|---|---|
| `tron_help_file`、`tron_level_up`、`tron_objective_ping`、`tron_subroutine_ping` | 四个提示图标 |
| `tron_buildpoints`、`tron_performance_ratings`、`tron_transfer_bar` | 构建点、性能评级、传输进度 |
| `tron_subroutine-menu`、`tron_lightcycle_scrn` | 子程序菜单、光轮菜单 |
| `tron_options` | 启动器的高级选项 |
| `tron_MP_throw` | 多人游戏扩展补丁的标题 |

## 保留原样

- 标志和商标：TRON、TRON 2.0、Killer App Mod、ENCOM、FCON、GameSpy、Intel
- 片头里的公司名和人名
- 启动器的 TRON 2.0 标志、试玩版主图和三个网站按钮
- 游戏自创的符号文字、数字和型号
- 设备面板上的微小标注、写字板上的信件，原图已经看不清
- `GLOBAL/CINEMATIC`：制作期的占位图，五个关卡文件引用了它，正常流程里应该看不到
- 没有关卡引用的旧贴图
