from pathlib import Path

from po2ymo import po2ymo


def main():
    root = Path(__file__).resolve().parent
    generated = root / "generated"
    generated.mkdir(exist_ok=True)
    resource = ['#include <windows.h>']
    for name, dialect in (("zh_CN", "SIMPLIFIED"), ("zh_TW", "TRADITIONAL")):
        po2ymo(root / "source" / f"{name}.po", generated / f"{name}.ymo")
        resource += [
            f"LANGUAGE LANG_CHINESE, SUBLANG_CHINESE_{dialect}",
            f'1 YMO "{name}.ymo"',
        ]
    (generated / "catalogs.rc").write_text(
        "\n".join(resource) + "\n", encoding="ascii"
    )


if __name__ == "__main__":
    main()
