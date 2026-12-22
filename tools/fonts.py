"""Fetch the open fonts that the Chinese lettering is made with.

usage: fonts.py [--out DIR]

All of them are under the SIL Open Font License 1.1 and come from the Google Fonts repository.
Files already present are only checked.
"""
import argparse
import hashlib
import urllib.request
from pathlib import Path

import lettering

BASE = "https://raw.githubusercontent.com/google/fonts/ba5b6e57f9ba58c967fbe54dafb5eaa12fcc77c9/ofl/"
FONTS = {
    "LXGWMarkerGothic-Regular.ttf": ("lxgwmarkergothic/LXGWMarkerGothic-Regular.ttf", "e6a55cfd5f18dc393f92670a164397a69242cb4eabe1d3feb5dc22fc4947a8ba"),
    "WDXLLubrifontSC-Regular.ttf": ("wdxllubrifontsc/WDXLLubrifontSC-Regular.ttf", "0134ed261d56aab8fa1860df677858c5d0d3ca899b2aa5430581c458a752e914"),
    "ZCOOLQingKeHuangYou-Regular.ttf": ("zcoolqingkehuangyou/ZCOOLQingKeHuangYou-Regular.ttf", "54f0c0df4308cd74cd0f2fd3494ae054dbc4a1fd6fa7d71f4807eb4cdd8b4136"),
    "NotoSansSC-VF.ttf": ("notosanssc/NotoSansSC%5Bwght%5D.ttf", "a3041811a78c361b1de50f953c805e0244951c21c5bd412f7232ef0d899af0da"),
    "NotoSerifSC-VF.ttf": ("notoserifsc/NotoSerifSC%5Bwght%5D.ttf", "050080d9255a86808f2945bffac582b31ef32bc36411ce29563b4961670c66f9"),
    "LongCang-Regular.ttf": ("longcang/LongCang-Regular.ttf", "e5bf2c3f24ef2327c6f136d8f73e2f9dfdf44896fdbeb35a9515f44777bb91bc"),
}


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--out", type=Path, default=lettering.FONT_DIR)
    a = p.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    for name, (address, digest) in FONTS.items():
        path = a.out / name
        if not path.is_file():
            with urllib.request.urlopen(BASE + address) as answer:
                data = answer.read()
            if hashlib.sha256(data).hexdigest() != digest:
                raise SystemExit("fonts: %s is not the expected version" % name)
            path.write_bytes(data)
        elif hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            raise SystemExit("fonts: %s is not the expected version" % path)
    print("%d fonts" % len(FONTS))


if __name__ == "__main__":
    main()
