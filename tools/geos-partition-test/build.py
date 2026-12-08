"""Build a standard sequential GEOS Convert file with cc65 on PATH."""
from pathlib import Path
import subprocess

HERE = Path(__file__).resolve().parent
subprocess.run([
    "cl65", "-t", "geos-cbm", "-O", "-o", "partition-test.cvt",
    "-m", "partition-test.map", "-Ln", "partition-test.lbl",
    "resources.grc", "partition-test.c", "iec.s",
], cwd=HERE, check=True)
path = HERE / "partition-test.cvt"
data = bytearray(path.read_bytes())
assert data[30:].startswith(b"PRG formatted GEOS file V1.0")
assert data[21] == 0  # sequential, not VLIR
start = int.from_bytes(data[254 + 69:254 + 71], "little")
size = len(data) - 508
end = start + size - 1
assert start == 0x400 and start <= end < 0x5C00
# grc65 emits start-1 and zero blocks for a sequential resource. Supply
# actual metadata rather than requiring the user's converter to repair it.
data[254 + 71:254 + 73] = end.to_bytes(2, "little")
data[28:30] = ((size + 253) // 254 + 1).to_bytes(2, "little")
path.write_bytes(data)
print(f"Built {path.name}: {len(data)} bytes, load ${start:04X}-${end:04X}")
