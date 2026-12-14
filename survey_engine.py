import io,json,sqlite3,datetime,threading
from pathlib import Path
from contextlib import closing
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
AREAS={"CDL Corn":"-93.6767,42.0576,-93.6727,42.0606","CDL Soy":"-93.687,42.048,-93.683,42.051","Ames 农田候选区":"-93.678,42.016,-93.674,42.019","Ames A":"-93.650,42.020,-93.646,42.023","Ames B":"-93.646,42.020,-93.642,42.023"}
def connect():
    db=sqlite3.connect(ROOT/"data/catalog.sqlite3",timeout=15)
    db.row_factory=sqlite3.Row
    db.execute("PRAGMA foreign_keys=ON")
    return db
with closing(connect()) as db, db:
    db.executescript("""
    CREATE TABLE IF NOT EXISTS products(source TEXT,product TEXT,bounds TEXT,image INTEGER REFERENCES images(id) ON DELETE CASCADE,PRIMARY KEY(source,product));
    CREATE TABLE IF NOT EXISTS samples(id INTEGER PRIMARY KEY AUTOINCREMENT,kind TEXT,meta TEXT,mask BLOB);
    CREATE TABLE IF NOT EXISTS links(sample INTEGER REFERENCES samples(id) ON DELETE CASCADE,image INTEGER REFERENCES images(id) ON DELETE RESTRICT,PRIMARY KEY(sample,image));
    CREATE TABLE IF NOT EXISTS runs(id INTEGER PRIMARY KEY AUTOINCREMENT,kind TEXT,params TEXT,status TEXT,detail TEXT DEFAULT '',result BLOB);
    """)
    if "code" not in [col[1] for col in db.execute("PRAGMA table_info(runs)")]:
        db.execute("ALTER TABLE runs ADD COLUMN code TEXT COLLATE NOCASE")
    db.execute("CREATE UNIQUE INDEX IF NOT EXISTS run_number ON runs(code)")

def png(a):
    stream=io.BytesIO()
    Image.fromarray(a).save(stream,format="PNG")
    return stream.getvalue()
MIXED='Ames 城乡交界'

def download(db,area,date):
    bounds='-93.681,42.032,-93.658,42.049' if area==MIXED else AREAS[area]
    size='1536x1152' if area==MIXED else '512x512'
    scene=PRODUCTS[date]
    product=scene+"-"+area
    query="SELECT image FROM products WHERE source='NAIP' AND product=?"
    row=db.execute(query,(product,)).fetchone()
    if row:return row[0]
    url=f"https://planetarycomputer.microsoft.com/api/data/v1/item/bbox/{bounds}/{size}.tif?collection=naip&item={scene}&assets=image"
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
    from cropland_check import assess
    stats,mask=assess(image(db,i),mask)
    return stats,png(mask.astype("uint8")*255)
def run(job):
    with closing(connect()) as db, db:
        claimed=db.execute("UPDATE runs SET status='运行中' WHERE id=? AND status='排队'",(job,))
        db.commit()
        if not claimed.rowcount:return
        row=db.execute("SELECT * FROM runs WHERE id=?",(job,)).fetchone()
        if not row:return

        db.commit()
        try:
            args=json.loads(row["params"])
            blob=None
            if row["kind"]=="下载":result={"入库影像":download(db,*args)}
            elif row["kind"]=="变化监测":result,blob=changes(db,*args)
            elif row["kind"]=="耕地提取":result,blob=crop(db,*args)
            elif row["kind"]=="道路提取":
                from road_core import extract_roads
                mask=extract_roads(image(db,args[0])["preview"])
                blob=png(mask.astype("uint8")*255)
                result={"候选道路像素":int(mask.sum())}
            else:result=predict(db,row["kind"],*args)
            status="完成"
        except Exception as exc:
            result={"失败原因":str(exc)}
            status="失败"
        db.execute("UPDATE runs SET status=?,detail=?,result=? WHERE id=?",(status,json.dumps(result,ensure_ascii=False),blob,job))
def enqueue(db,kind,args):
    with db:
        i=db.execute("INSERT INTO runs(kind,params,status) VALUES(?,?,'排队')",(kind,json.dumps(args,ensure_ascii=False))).lastrowid
    threading.Thread(target=run,args=(i,),daemon=True).start()
    return i
def features(db,meta):
    days=[]
    values=[]
    for i in meta["ids"]:
        row=image(db,i)
        date=datetime.date.fromisoformat(row["captured"])
        if date.year!=meta["year"]:raise ValueError("请使用同一年内的生长季影像")
        with MemoryFile(row["original"]) as m,m.open() as ds:
            red,nir=meta["bands"]
            if red==nir or max(red,nir)>ds.count:raise ValueError("红光与近红外波段选择无效")
            region=geometry_mask([transform_geom("EPSG:4326",ds.crs,g) for g in meta["geometry"]],ds.shape,ds.transform,invert=True)
            a,b=ds.read([red,nir],masked=True).astype("float32").filled(np.nan)
            valid=region & np.isfinite(a+b) & ((a+b)>0)
            if valid.any():
                days.append(date.timetuple().tm_yday)
                values.append(float(np.median((b[valid]-a[valid])/(b[valid]+a[valid]))))
    if len(set(days))<3:raise ValueError("至少需要三个有效观测日期")
    order=np.argsort(days)
    series=np.interp(np.linspace(min(days),max(days),6),np.array(days)[order],np.array(values)[order])
    return series.tolist()

def predict(db,kind,target):
    import hashlib
    rows={r["id"]:json.loads(r["meta"]) for r in db.execute("SELECT id,meta FROM samples WHERE kind=?",(kind,))}
    t=rows[target]
    training={i:r for i,r in rows.items() if r["plot"]!=t["plot"] and r["season"]==t["season"] and r["bands"]==t["bands"] and r["label"] not in (None,"") and (kind=="作物分类" or r["crop"]==t["crop"])}
    version=hashlib.sha256(json.dumps(training,sort_keys=True).encode()).hexdigest()[:12]
    result={"地块":t["plot"],"年份":t["year"],"季次":t["season"],"训练样本":list(training),"版本":version}
    if kind=="作物分类":
        labels=sorted(set(r["label"] for r in training.values()))
        if len(labels)<2:raise ValueError("排除目标地块后需要至少两类调查样本")
        centers=[np.mean([r["series"] for r in training.values() if r["label"]==k],axis=0) for k in labels]
        result.update(模型="NDVI 六期最近类中心 v1",作物=labels[np.argmin(np.linalg.norm(np.array(centers)-t["series"],axis=1))])
    else:
        if len(training)<4:raise ValueError("需要至少四份其他地块的同作物实测单产")
        def design(r):return [1,np.mean(r["series"]),max(r["series"])]
        x=np.asarray([design(r) for r in training.values()])
        if np.linalg.matrix_rank(x)<3:raise ValueError("样本特征差异不足")
        coef=np.linalg.lstsq(x,[r["label"] for r in training.values()],rcond=None)[0]
        result.update(模型="NDVI 均值和峰值线性回归 v1",作物=t["crop"],单产=float(design(t)@coef),单位="kg/ha",系数=coef.tolist())
    return result

def recover():
    with closing(connect()) as db, db:
        db.execute("UPDATE runs SET status='排队' WHERE status='运行中'")
        ids=[r[0] for r in db.execute("SELECT id FROM runs WHERE status='排队'")]
    for job in ids:
        run(job)
