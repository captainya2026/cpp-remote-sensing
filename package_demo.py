import hashlib, sqlite3
from pathlib import Path
samples={
 "before":"91815e3ba275716b18335dc5cc28bcbfbd055184435ab836d68b6baf029cbc00",
 "after":"de86244c7816517149ac8f1190362d8f81fbfaaf43603580f6555c1e1c054c2e",
 "soy":"95a95040dfeb7ae465aaf2162953e671098e6f41d1d3127366b6a5d3ff8ec820",
 "mixed":"88df6188808b9f19df4cc1b4101da59b051b78ab4bfb8b7121f9f234ea1be2ab"}
def prepare():
    folder=Path("build/public_samples")
    folder.mkdir(exist_ok=True)
    db=sqlite3.connect("file:data/catalog.sqlite3?mode=ro",uri=True)
    for raw, in db.execute("SELECT original FROM images JOIN products ON products.image=images.id WHERE source='NAIP'"):
        for name,sha in samples.items():
            if hashlib.sha256(raw).hexdigest()==sha:(folder/(name+".tif")).write_bytes(raw)
    db.close()
    for name,sha in samples.items():
        if hashlib.sha256((folder/(name+".tif")).read_bytes()).hexdigest()!=sha:raise ValueError(name)
prepare()

import json,os,zipfile,sys
from datetime import datetime
from shutil import copy2,copytree
from tempfile import TemporaryDirectory

packages=Path("build/gis-env/Lib/site-packages")
vs=Path(os.environ['ProgramFiles'])/'Microsoft Visual Studio'
crt=sorted(vs.glob("*/*/VC/Redist/MSVC/*/x64/Microsoft.VC*.CRT"))[-1]
destination=Path(sys.argv[1]) if len(sys.argv)>1 else Path("build/RemoteLab-"+datetime.now().strftime("%Y%m%d-%H%M%S")+".zip")
with TemporaryDirectory(dir="build") as tmp:
    out=Path(tmp)/"RemoteLab"
    def put(src,target):
        path=out/target
        path.parent.mkdir(parents=True,exist_ok=True)
        if Path(src).is_dir():copytree(src,path)
        else:copy2(src,path)
    put("build/Release/remote_backend.exe","RemoteLab.exe")
    for dll in [*Path("build/Release").glob("opencv_world*0.dll"),*crt.glob("*.dll")]:put(dll,dll.name)
    assert list(out.glob('opencv_world*.dll'))
    for folder in ['rasterio.libs','rasterio/gdal_data','rasterio/proj_data','certifi/cacert.pem']:
        put(packages/folder,"runtime/"+folder)
    for dll in (packages/'onnxruntime/capi').glob('*.dll'):put(dll,"runtime/onnxruntime/capi/"+dll.name)
    for name in ["native.html","native.js","native.css","plots.csv"]:put("web/"+name,"web/"+name)
    for name in ["teaching.json","model-sources.json"]:put(name,name)
    for name in samples:put("build/public_samples/"+name+".tif","samples/"+name+".tif")
    for crop,digest in [("Spring","268d9b633b40e41ac3d1847e14fcd802"),("Winter","ea1ccb9fe9042c45e6791520246e04d4")]:
        name=crop+"_wheat_data.csv"
        if hashlib.md5((Path("build")/name).read_bytes()).hexdigest()!=digest:raise ValueError(name)
        put("build/"+name,"samples/"+name)
    sources=json.loads(Path("model-sources.json").read_text())
    # Locally converted OpenCV-compatible variant of the EuroSAT model.
    sources["eurosat-resnet50-opencv.onnx"]={"sha256":"eb6924c709d9bc2da611d0706334090f6a0256408a477b4837e15f2b7c79b721"}
    for name in ["eurosat-resnet50-opencv.onnx","panoptes-buildings-v1.onnx","flair_12cl_resnet34_unet.onnx","deepness-roads.onnx"]:
        if hashlib.sha256((Path("models")/name).read_bytes()).hexdigest()!=sources[name]["sha256"]:raise ValueError(name)
        put("models/"+name,"models/"+name)
    for name in ["LICENSE","ThirdPartyNotices.txt"]:put(packages/"onnxruntime"/name,"licenses/onnxruntime/"+name)
    for path in packages.glob("rasterio-*.dist-info/licenses"):put(path,"licenses/rasterio")
    if Path("C:/opencv/LICENSE.txt").exists():put("C:/opencv/LICENSE.txt","licenses/OpenCV.txt")
    for path in Path("third_party/cpp-httplib").glob("LICENSE*"):put(path,"licenses/httplib.txt")
    put("DEMO.txt","使用说明.txt")
    (out/"portable.ini").write_text("offline=1\n")
    files=[p for p in out.rglob('*') if p.is_file()]
    assert not any(p.suffix in ('.py','.pyc','.sqlite3','.pyd') for p in files)
    with zipfile.ZipFile(destination,"x",zipfile.ZIP_DEFLATED,compresslevel=1) as archive:
        for p in files:archive.write(p,p.relative_to(tmp))
    print(destination.resolve(),len(files),destination.stat().st_size)
