"""Pack the unchanged portal resources and the bundled Xiaozhi font into the 2 MiB slot."""
from pathlib import Path
import re
import sys
import zlib

here = Path(__file__).resolve().parent
src = (here / "display/fonts/xiaozhi_font_22.c").read_text(encoding="utf8")
pattern = r"static const uint8_t bitmaps\[\] = \{(.*?)\};"
bitmap = re.search(pattern, src, flags=re.S)[1]
data = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]+)", bitmap))
assert len(data) == 380350
code = [re.sub(pattern, "static uint8_t *bitmaps;", src, flags=re.S),
        '#include "libs/lodepng/lodepng.h"', '#include <string.h>']
init = ["bool LoadResources(void) {", "unsigned char *out = NULL; size_t len = 0;"]
assets = here / "vendor/esp-wifi-connect/assets"
for name in ("wifi_configuration.html", "wifi_configuration_done.html", "wifi_config_group.js", None):
    raw = (assets / name).read_bytes() + b"\0" if name else data
    target = "_binary_" + name.replace(".", "_") + "_start" if name else "bitmaps"
    if name:
        code.append(f'char {target}[{len(raw)}] __attribute__((section(".psram_noinit.portal"),aligned(16)));')
    packed = zlib.compress(raw, 9)
    assert zlib.decompress(packed) == raw
    code.append(f"static const unsigned char z{target}[] = {{")
    for pos in range(0, len(packed), 24):
        code.append("".join(f"0x{v:02x}," for v in packed[pos:pos+24]))
    code.append("};")
    init.append(f"if (lodepng_zlib_decompress(&out,&len,z{target},sizeof(z{target}),"
                f"&lodepng_default_decompress_settings) || len != {len(raw)}) return false;")
    if name:
        init.append(f"memcpy({target},out,len); lv_free(out); out = NULL; len = 0;")
    else:
        init.append("bitmaps = out;")
out = Path(sys.argv[1])
result = "\n".join(code + init + ["return true;", "}", ""])
if not out.exists() or out.read_text(encoding="utf8") != result:
    out.write_text(result, encoding="utf8")
