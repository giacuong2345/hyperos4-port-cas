# Đóng gói trình cài đặt ARM64 vào update-binary (shell) dưới dạng base64.
# Cách dùng: pack-entry.py <cas-recovery-arm64> <update-binary ra> "<dòng tiêu đề>"
import base64, gzip, hashlib, sys
from pathlib import Path
here = Path(__file__).resolve().parent
binary, out, banner = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3]
if any(c in banner for c in "'\\`$\n"):
    sys.exit("banner chứa ký tự không an toàn")
data = binary.read_bytes()
p = base64.b64encode(gzip.compress(data, compresslevel=9, mtime=0)).decode()
s = (here / "update-binary.template").read_text()
s = s.replace("@@PAYLOAD@@", "\n".join(p[i:i + 76] for i in range(0, len(p), 76)))
s = s.replace("@@SHA@@", hashlib.sha256(data).hexdigest()).replace("@@BANNER@@", banner)
out.parent.mkdir(parents=True, exist_ok=True)
out.write_text(s, encoding="ascii", newline="\n")
