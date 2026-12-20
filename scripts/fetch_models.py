from pathlib import Path
import hashlib
import json
import urllib.request
import shutil
import sys

root = Path(__file__).resolve().parents[1]
folder = root / "models"
folder.mkdir(exist_ok=True)
def matches(path, digest):
    if not path.is_file():
        return False
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest() == digest

for name, spec in json.loads((root / "config" / "model-sources.json").read_text()).items():
    path = folder / name
    if matches(path, spec["sha256"]):
        continue
    if "--check" in sys.argv:
        raise SystemExit("Missing or damaged model: "+name)
    part = path.with_suffix(".part")
    with urllib.request.urlopen(spec["url"], timeout=120) as source, part.open("wb") as target:
        shutil.copyfileobj(source, target)
    if not matches(part, spec["sha256"]):
        raise ValueError("Checksum mismatch: " + name)
    part.replace(path)

dest = folder / "eurosat-resnet50-opencv.onnx"
digest = "eb6924c709d9bc2da611d0706334090f6a0256408a477b4837e15f2b7c79b721"
if not matches(dest, digest):
    if "--check" in sys.argv:
        raise SystemExit("Missing or damaged model: "+dest.name)
    import onnx
    net = onnx.load(folder / "eurosat-resnet50.onnx")
    for dim, size in zip(net.graph.input[0].type.tensor_type.shape.dim, (1, 3, 224, 224), strict=True):
        dim.dim_value = size
    tmp = dest.with_suffix(".part")
    onnx.save(net, tmp)
    if not matches(tmp, digest):
        raise ValueError("Converted EuroSAT model checksum mismatch")
    tmp.replace(dest)
print("Model files verified.")
