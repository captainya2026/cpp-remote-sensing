"""Read-only catalog helpers and HTTP client for the native analysis service."""
import io,json,sqlite3,time,os
from pathlib import Path
from contextlib import closing
import numpy as np
import requests
from PIL import Image

ROOT=Path(__file__).parent
API="http://127.0.0.1:8080/api"
CONFIG=json.loads((ROOT/"teaching.json").read_text(encoding="utf8"))
MIXED="Ames 城乡交界"
AREAS={k:v for k,v in CONFIG["areas"].items() if k!=MIXED}
PRODUCTS=CONFIG["products"]

def connect():
    db=sqlite3.connect(Path(os.getenv("REMOTE_SENSING_DATA_DIR",ROOT/"data"))/"catalog.sqlite3",timeout=15)
    db.row_factory=sqlite3.Row
    db.execute("PRAGMA foreign_keys=ON")
    return db

def native(op,payload):
    r=requests.post(API+"/native/"+op,json=payload,timeout=120)
    if not r.ok:raise ValueError(r.json().get("error","分析请求失败"))
    return r.json()

def image(db,i):
    row=db.execute("SELECT * FROM images WHERE id=?",(i,)).fetchone()
    if not row:raise ValueError("影像已删除")
    return row

def enqueue(db,kind,args):
    return native("enqueue",{"kind":kind,"args":args})["id"]

def download(db,area,date):
    product=PRODUCTS[date]+"-"+area
    existing=db.execute("SELECT image FROM products WHERE source='NAIP' AND product=?",(product,)).fetchone()
    if existing:return existing[0]
    job=enqueue(db,"下载",[area,date])
    for _ in range(480):
        row=db.execute("SELECT status,detail FROM runs WHERE id=?",(job,)).fetchone()
        if not row:raise ValueError("下载记录已删除")
        if row[0]=="完成":return json.loads(row[1])["入库影像"]
        if row[0]=="失败":raise ValueError(json.loads(row[1])["失败原因"])
        time.sleep(.5)
    raise TimeoutError("任务仍在后台运行，可在自动下载中查看。")

def features(db,meta):
    return native("features",meta)

def fit(x,data,mode):
    import pandas as pd
    plots=[]
    for plot,values in x.iterrows():
        row=data.loc[plot]
        label="" if pd.isna(row.crop) else str(row.crop).strip()
        y=row.get("yield_kg_ha")
        missing=pd.isna(y)
        if mode=="yield" and not label:raise ValueError("估产必须提供作物类别")
        plots.append(dict(id=str(plot),label=label,x=values.tolist(),
                          test=bool(missing if mode=="yield" else not label),
                          **{"yield":None if missing else float(y)}))
    return native("fit",dict(mode=mode,plots=plots))

def png(image):
    buf=io.BytesIO()
    Image.fromarray(np.asarray(image)).save(buf,format="PNG")
    return buf.getvalue()

def binary(op,raw):
    r=requests.post(API+"/native/"+op,data=raw,timeout=120)
    if not r.ok:raise ValueError(r.json().get("error","计算失败"))
    return r.json()

def batch(op,content,**options):
    from uuid import uuid4
    key=uuid4().hex
    path=ROOT/"build"/"inputs"/(key+".bin")
    path.parent.mkdir(parents=True,exist_ok=True)
    try:
        with path.open("xb") as stream:
            if isinstance(content,np.ndarray):content.tofile(stream)
            else:stream.write(content)
        return native(op,dict(key=key,**options))
    finally:
        path.unlink(missing_ok=True)
