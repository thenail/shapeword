"""Puts first.json into both installers, between their marks. With --check: only says whether it is there already."""

import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    with open(os.path.join(HERE, "first.json"), encoding="utf-8") as f:
        scene = f.read().strip()
    wrong = []
    for name in ("install.ps1", "install.sh"):
        path = os.path.join(HERE, name)
        with open(path, encoding="utf-8", newline="") as f:
            old = f.read()
        new, found = re.subn(r"(?ms)^#FIRST SCENE$.*?^#END$", lambda _: f"#FIRST SCENE\n{scene}\n#END", old)
        if found != 1:
            raise SystemExit(f"{name}: the marks are not there")
        if new != old:
            wrong.append(name)
            if "--check" not in sys.argv:
                with open(path, "w", encoding="utf-8", newline="") as f:
                    f.write(new)
    if wrong and "--check" in sys.argv:
        raise SystemExit(f"{' and '.join(wrong)}: not the scene of first.json; run embed.py")


if __name__ == "__main__":
    main()
