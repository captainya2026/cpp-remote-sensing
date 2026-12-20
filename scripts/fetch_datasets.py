from pathlib import Path
import hashlib
import json
import shutil
import sys
import urllib.request
from tempfile import NamedTemporaryFile

root = Path(__file__).resolve().parents[1]
data = root / "datasets"
config = json.loads((root / "config/teaching.json").read_text(encoding="utf8"))
sources = {
    "barley.json": ("https://cdn.jsdelivr.net/npm/vega-datasets@2.9.0/data/barley.json", "800faf5a0524e2145822a72af7821e153b80ad3433631f4bd30100b24c9fa2bc"),
    "uci.zip": ("https://archive.ics.uci.edu/static/public/525/crop+mapping+using+fused+optical+radar+data+set.zip", "6068727400df7cc12b397d572c9293220cba2515aed6d7573f40cf009a571c3a"),
}
for season, digest in [("Spring","297e2733b09fcc93f6ed7e25ae59cb7c513e995f50d38b2b243772bc60e92950"),
                       ("Winter","7ce89fae339ff1f1f351f21c8d376c78862d5e9451256b9749d9f776defed0ef")]:
    name = season + "_wheat_data.csv"
    sources[name] = ("https://zenodo.org/records/17970104/files/" + name + "?download=1", digest)
for name, item in config["samples"].items():
    bbox = config["areas"][item["area"]]
    product = config["products"][item["date"]]
    size = "1536x1152" if name == "mixed" else "512x512"
    url = f"https://planetarycomputer.microsoft.com/api/data/v1/item/bbox/{bbox}/{size}.tif?collection=naip&item={product}&assets=image"
    sources["public_samples/"+name+".tif"] = (url, item["sha256"])

def valid(path, digest):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream,"sha256").hexdigest() == digest

def prepare(name, url, digest):
    path = data / name
    if path.exists():
        if valid(path,digest):
            return
        raise ValueError("Local checksum mismatch. Move the file aside to download again.")
    if "--check" in sys.argv:
        raise FileNotFoundError(name)
    path.parent.mkdir(parents=True,exist_ok=True)
    with NamedTemporaryFile(dir=path.parent,delete=False) as target:
        temp = Path(target.name)
    try:
        with urllib.request.urlopen(url,timeout=120) as response,temp.open("wb") as out:
            shutil.copyfileobj(response,out)
        if not valid(temp,digest):
            raise ValueError("Unexpected source checksum")
        temp.rename(path)
    finally:
        temp.unlink(missing_ok=True)

failed = []
for name,(url,digest) in sources.items():
    try:
        prepare(name,url,digest)
        print("Verified",name)
    except Exception as exc:
        print(name,exc)
        failed.append(name)
if failed:
    sys.exit("Unavailable teaching files: "+", ".join(failed))
