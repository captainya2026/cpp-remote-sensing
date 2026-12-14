import io,json,sqlite3,datetime,threading
from pathlib import Path
import numpy as np
import requests
from PIL import Image
from rasterio.io import MemoryFile
from rasterio.warp import reproject,Resampling
from rasterio.features import geometry_mask
from rasterio.warp import transform_geom

ROOT=Path(__file__).parent
API="http://127.0.0.1:8080/api"
PRODUCTS={"2021-08-18":"ia_m_4209359_se_15_060_20210818","2023-09-02":"ia_m_4209359_se_15_030_20230902_20240104","2025-08-13":"ia_m_4209359_se_15_060_20250813"}
AREAS={"Ames A":"-93.650,42.020,-93.646,42.023","Ames B":"-93.646,42.020,-93.642,42.023"}
def connect():
    db=sqlite3.connect(ROOT/"data/catalog.sqlite3",timeout=15)
    db.row_factory=sqlite3.Row
    db.execute("PRAGMA foreign_keys=ON")
    return db
with connect() as db:
    db.executescript("""
    CREATE TABLE IF NOT EXISTS products(source TEXT,product TEXT,bounds TEXT,image INTEGER REFERENCES images(id) ON DELETE CASCADE,PRIMARY KEY(source,product));
    CREATE TABLE IF NOT EXISTS samples(id INTEGER PRIMARY KEY AUTOINCREMENT,kind TEXT,meta TEXT,mask BLOB);
    CREATE TABLE IF NOT EXISTS links(sample INTEGER REFERENCES samples(id) ON DELETE CASCADE,image INTEGER REFERENCES images(id) ON DELETE RESTRICT,PRIMARY KEY(sample,image));
    CREATE TABLE IF NOT EXISTS runs(id INTEGER PRIMARY KEY AUTOINCREMENT,kind TEXT,params TEXT,status TEXT,detail TEXT DEFAULT '',result BLOB);
    """)
def png(a):
    stream=io.BytesIO()
    Image.fromarray(a).save(stream,format="PNG")
    return stream.getvalue()
def download(db,area,date):
    bounds=AREAS[area]
    scene=PRODUCTS[date]
    product=scene+"-"+area
    query="SELECT image FROM products WHERE source='NAIP' AND product=?"
    row=db.execute(query,(product,)).fetchone()
    if row:return row[0]
    url=f"https://planetarycomputer.microsoft.com/api/data/v1/item/bbox/{bounds}/512x512.tif?collection=naip&item={scene}&assets=image"
    r=requests.get(url,timeout=60)
    r.raise_for_status()
    with MemoryFile(r.content) as mem,mem.open() as src:
        if not src.crs or src.count<4 or not src.dataset_mask().any():raise ValueError("无有效覆盖")
        preview=png(src.read([1,2,3]).transpose(1,2,0))
    with db:
        db.execute("BEGIN IMMEDIATE")
        row=db.execute(query,(product,)).fetchone()
        if row:return row[0]
        i=db.execute("INSERT INTO images(id,name,area,captured,original,preview) SELECT last_id+1,?,?,?,?,? FROM catalog_ids WHERE kind='image'",("NAIP "+area+" "+date,area,date,r.content,preview)).lastrowid
        db.execute("INSERT INTO products VALUES('NAIP',?,?,?)",(product,bounds,i))
        return i
def image(db,i):
    row=db.execute("SELECT * FROM images WHERE id=?",(i,)).fetchone()
    if not row:raise ValueError("影像已删除")
    return row
def infer(db,i):
    import time
    r=requests.post(f"{API}/catalog/{i}/tasks?threshold=buildings",timeout=20)
    r.raise_for_status()
    tid=r.json()["task_id"]
    for _ in range(600):
        row=db.execute("SELECT state,result,error FROM tasks WHERE id=?",(tid,)).fetchone()
        if not row:raise ValueError("任务已删除")
        if row[0]=="completed":return np.array(Image.open(io.BytesIO(row[1])))
        if row[0]=="failed":raise ValueError(row[2])
        time.sleep(.5)
    raise TimeoutError("建筑任务超时")
def changes(db,first,second):
    a,b=image(db,first),image(db,second)
    if not a["captured"] or a["captured"]>=b["captured"]:raise ValueError("请按采集日期选择前后期")
    with MemoryFile(a["original"]) as ma,MemoryFile(b["original"]) as mb,ma.open() as x,mb.open() as y:
        if not x.crs or not y.crs:raise ValueError("两期影像均需要空间参考")
        def align(arr):
            out=np.zeros(x.shape,np.uint8)
            reproject(arr,out,src_transform=y.transform,src_crs=y.crs,dst_transform=x.transform,dst_crs=x.crs,resampling=Resampling.nearest)
            return out
        valid=(x.dataset_mask()>0)&(align(y.dataset_mask())>0)
        if not valid.any():raise ValueError("无公共有效区")
        before=infer(db,first)
        after=align(infer(db,second))
        before[~valid]=0
        after[~valid]=0
        response=requests.post(API+"/masks/compare",files={"first":("a.png",png(before)),"second":("b.png",png(after))},timeout=60)
        response.raise_for_status()
        cls=np.frombuffer(response.content,np.uint8).reshape(x.shape)
        result=np.array([[230,235,238],[235,113,43],[38,125,209],[55,133,84]],np.uint8)[cls]
        result[~valid]=0
        return dict(zip(["橙色新增","蓝色减少","绿色共有"],[int((cls==k).sum()) for k in (1,2,3)])),png(result)
def crop(db,i):
    r=requests.post(API+"/images/flair",files={"image":("rgb.png",image(db,i)["preview"])},timeout=300)
    r.raise_for_status()
    mask=np.isin(np.asarray(Image.open(io.BytesIO(r.content))),[10,11])
    return {"候选耕地像素":int(mask.sum()),"模型":"FLAIR-INC 10+11"},png(mask.astype("uint8")*255)
def run(job):
    with connect() as db:
        row=db.execute("SELECT * FROM runs WHERE id=?",(job,)).fetchone()
        if not row:return
        db.execute("UPDATE runs SET status='运行中' WHERE id=?",(job,))
        db.commit()
        try:
            args=json.loads(row["params"])
            blob=None
            if row["kind"]=="下载":result={"入库影像":download(db,*args)}
            elif row["kind"]=="变化监测":result,blob=changes(db,*args)
            elif row["kind"]=="耕地提取":result,blob=crop(db,*args)
            else:result=predict(db,row["kind"],*args)
            status="完成"
        except Exception as exc:
            result={"失败原因":str(exc)}
            status="失败"
        db.execute("UPDATE runs SET status=?,detail=?,result=? WHERE id=?",(status,json.dumps(result,ensure_ascii=False),blob,job))
def enqueue(db,kind,args):
    with db:
        i=db.execute("INSERT INTO runs(kind,params,status) VALUES(?,?,'排队')",(kind,json.dumps(args,ensure_ascii=False))).lastrowid
    threading.Thread(target=run,args=( i,),daemon=True).start()
    return i
