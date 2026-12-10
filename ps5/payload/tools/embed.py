#!/usr/bin/env python3
"""把网页 UI 嵌入成 C 数组，供 PS5 payload 直接返回。"""

import sys

src, dst = sys.argv[1], sys.argv[2]
data = open(src, "rb").read()

with open(dst, "w", encoding="utf-8") as f:
    f.write("/* 由 tools/embed.py 自动生成，勿手改 */\n")
    f.write("#ifndef GSYNC_UI_HTML_H\n#define GSYNC_UI_HTML_H\n")
    f.write("static const unsigned char gs_ui_html[] = {\n")
    for i in range(0, len(data), 16):
        chunk = data[i : i + 16]
        f.write("    " + ",".join(str(b) for b in chunk) + ",\n")
    f.write("};\n")
    f.write("static const unsigned int gs_ui_html_len = %d;\n" % len(data))
    f.write("#endif\n")
