# SPDX-License-Identifier: GPL-3.0-or-later
import sys


def run():
    if "--make-icon" in sys.argv:
        # --make-icon <out.png|out.ico> [size]
        from .icon import write_icon
        k = sys.argv.index("--make-icon")
        out = sys.argv[k + 1]
        size = int(sys.argv[k + 2]) if len(sys.argv) > k + 2 else 512
        return write_icon(out, size)
    from .gui import main
    return main()


if __name__ == "__main__":
    sys.exit(run())
