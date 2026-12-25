"""List the pairs of characters that belong to one word, so that a line does not end between them.

usage: words.py [--check]

Runs the word breaker of Windows (icu.dll, Windows 10 1903 or later) over the catalog and adds the
names of the glossary and the words listed below. A pair is kept when it stands
inside a word more often than between two. The result, locales/zh-CN/words.txt, is part of the add-on; run this again when texts change.
--check only reports whether the file is up to date.
"""
import collections
import ctypes
import json
import re
import sys

import catalog

FILE = catalog.LOCALE / "words.txt"
HAN = re.compile("[\u4e00-\u9fff]")
COLUMNS = 40

# Words the breaker takes apart: terms of computers and games, compounds, verbs with their result.
WORDS = """
鼠标 摇杆 滚轮 宽带 带宽 伽马值 色深 预设 回正 准星 贴图 死区 联网 互联网 局域网 局域 多边形 菲涅耳 各向异性 曳光 中键 右键 左键 按键 键盘
关卡 读取 纹理 晃动 音频 单人 多人 左转 右转 未满 非空 密钥 翻转 解锁 互锁 保真度 重置 缓存 帧率 优化 光标 显卡 声卡 超时 封禁 试玩版 绑定 重试 耗尽
护盾 尖刺 手动 自动 护甲 缩放 叠加 格挡 芯片 主板 点击 链接 序号 主管线 管线 逃离 货舱 逆时针 重启 狙击枪 闪存 秘银 能耗 变焦 飘忽 制导 腿部 图标 滤除
供应 下移 清空 卸载 辉光 蓝队 红队 绿队 橙队 紫队 白队 青队 黄队 停机 路由器 朋克 蓝屏 死机 硅片 上传 单败 双败 开赛 对阵 开局 棒基元 球基元 盘基元
防暴盾 近战 长电 电击 痛殴 霰弹枪 弹体 爆头 射速 回充 发件人 收件人 敬请 编程 猎头 裁掉 误射 警长 晚点 评语 挑细选 抹除 街机 预估 声码器 词库 拼图 后患
催人 持证 证药 站点 烟幕弹 罪证 组件 调试 参赛 储物柜 接入 导向 车手 阵列 缆索 离线 操控 通关 囚室 熔毁 横幅 附赠 豆袋 强效 营销 调派 拥堵 实时 监控 字符串
披萨 外卖 猫粮 频编 总线 塔楼 分号 圆环 空槽 槽位 拉远 车把 舵轮 巨舰 黑客 超载 车型 青蜂 揭秘 旧区 未解 分值 苦短 写入 势头 止损 线程 待机 解压 卡顿
绝佳 顶级 单色 兆字节 存盘 猎杀 贵客 价码 登舰 接线 断路器 熔断 飞来 内行 打转 苗头 躲进 涌入 惊叹 节能 停摆 自鸣 抽调 头衔 菜鸟 提速 图元 花哨 竞速
人员 队员 职员 成员 管理员 旁观者 工程师 技术员 获胜者 追随者 吞噬者 探查者 搜寻者 使用者
服务器 解调器 调节器 发射器 处理器 模拟器 计算器 耦合器 调制器 稳定器 驱动器 解码器 监视器 浏览器 计数器 飞行器 发生器 显示器 编译器 通信器 生成器 渲染器
竞技场 实验室 办公室 储藏室 控制室 训练室 传输站 回收站 安保站 装备站 控制站 终端站 进度条 控制台 控制塔 酒吧 集结区 奖励区 缓冲区 控制区 处理区 传输区
生成区 空闲区 控制环 安全环 出口环 示意图 对话图 分辨率 灵敏度 能源路 训练网 数据库 指挥舱 指挥舰 编号 二进制 十进制 十六进制 客户端 网络端 终端 房间
默认值 生命值 能量值 偏移值 初始化 碎片化 随机化 数字化 格式化 序列化 最优化 自定义 快速读取 读取中 检测到 听到 接收到 联系到 找到 回到 遇到 达到 收到 看到 得到 撞到 拿到
分解 淘汰赛 巡回赛 决赛 单循环 队伍 本轮 每场 胜场 开火键 召回键 修饰键 空格键 快捷键 前进 后退
进来 进不来 进去 进不去 出来 出不来 出去 回来 回不来 过来 过去 上来 下来 起来 做不到 用不了 受不了 忍不住 来不及 撑得住 找不到 看不到 打不开 连不上 跟得上 跟不上 赶不上
""".split()


def breaker():
    icu = ctypes.WinDLL("icu.dll")
    icu.ubrk_open.restype = ctypes.c_void_p
    icu.ubrk_open.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_void_p, ctypes.c_int32, ctypes.POINTER(ctypes.c_int)]
    icu.ubrk_next.argtypes = icu.ubrk_close.argtypes = [ctypes.c_void_p]

    def ends(text):
        units = ctypes.create_unicode_buffer(text)
        error = ctypes.c_int()
        b = icu.ubrk_open(1, b"zh", units, len(text), ctypes.byref(error))
        if error.value > 0:
            sys.exit("words: icu.dll reports error %d" % error.value)
        out = set()
        while (at := icu.ubrk_next(b)) != -1:
            out.add(at)
        icu.ubrk_close(b)
        return out
    return ends


def names():
    """Chinese terms of the glossary."""
    text = (catalog.LOCALE / "GLOSSARY.md").read_text(encoding="utf-8")
    cells = [c.strip() for line in text.splitlines() if line.startswith("|") for c in line.split("|")]
    return {w for c in cells for w in re.split("[ ·、；/（）]+", c) if re.fullmatch("[\u4e00-\u9fff]{2,4}", w)}


def pairs():
    ends = breaker()
    votes = collections.Counter()
    data = json.loads((catalog.LOCALE / "strings.json").read_text(encoding="utf-8"))
    terms = names() | set(WORDS)
    find = re.compile("|".join(sorted(terms, key=lambda w: (-len(w), w))))
    for entry in data["strings"]:
        text = re.sub("<[^>]*>", "", entry["target"] or "")
        cuts = ends(text)
        for m in find.finditer(text):
            cuts -= set(range(m.start() + 1, m.end()))
        for i in range(1, len(text)):
            if HAN.match(text[i - 1]) and HAN.match(text[i]):
                votes[text[i - 1:i + 1]] += -1 if i in cuts else 1
    return sorted(p for p, n in votes.items() if n > 0)


def load():
    text = "".join(FILE.read_text(encoding="utf-8").split("\n"))
    return [text[i:i + 2] for i in range(0, len(text), 2)]


if __name__ == "__main__":
    found = pairs()
    if "--check" in sys.argv:
        if found != load():
            sys.exit("words: words.txt is out of date")
        print("words: up to date")
        sys.exit()
    rows = ["".join(found[i:i + COLUMNS]) for i in range(0, len(found), COLUMNS)]
    FILE.write_text("\n".join(rows) + "\n", encoding="utf-8", newline="\n")
    print("%d pairs" % len(found))
