"""Run with build/gis-env/Scripts/python.exe tests/python/check_native.py after Release build."""
import json, os, sqlite3, subprocess, sys, tempfile, time
from pathlib import Path
from contextlib import closing
import numpy as np
import requests
from rasterio.io import MemoryFile
from rasterio.transform import from_origin

root=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(root/"python"))
import services.survey_engine as client
client.API="http://127.0.0.1:18080/api"
post=client.native

def check(server,db):
    for _ in range(100):
        if server.poll() is not None:raise RuntimeError("Test server exited")
        try:
            requests.get(client.API+"/health",timeout=.3).raise_for_status()
            break
        except requests.ConnectionError:time.sleep(.1)
    else:raise TimeoutError("Test server")
    with MemoryFile() as f:
        with f.open(driver="GTiff",width=16,height=16,count=4,dtype="uint8",
                    crs="EPSG:4326",transform=from_origin(10,11,.0625,.0625)) as raster:
            a=np.full((4,16,16),10,np.uint8)
            a[3]=30
            raster.write(a)
        raw=f.read()
    meta=client.binary("geo",raw)
    assert meta["bands"]==4 and meta["valid"]==256
    geometry={"type":"Polygon","coordinates":[[[10,10],[11,10],[11,11],[10,11],[10,10]]]}
    assert client.batch("indices",raw,plots={"A":geometry},red=1,nir=4)=={"A":.5}
    mask=np.zeros((16,16),np.uint8)
    mask[:4,:4]=255
    mask[-1,-1]=255
    png=client.png(mask)
    out=requests.post(client.API+"/native/clean?radius=0&minimum=2",data=png,timeout=20)
    assert client.binary("regions",out.content)["total"]==16
    assert client.binary("quality",png)["IoU"]==1
    with db:
        for i in [1,2]:
            db.execute("INSERT INTO images(id,name,area,captured,original,preview) VALUES(?,?,'A',?,?,?)",
                       (i,str(i),f"2024-01-0{i}",raw,png))
    report=requests.get(client.API+"/catalog/1/quality",timeout=10).json()
    assert report["bands"]==4 and report["referenced"] and report["validFraction"]==1
    assert report["bright"]==17/256 and report["dark"]==239/256
    assert report["entropy"]>0 and report["sharpness"]>0
    assert requests.get(client.API+"/catalog/999/quality",timeout=5).status_code==404
    prior=db.execute("SELECT count(*) FROM runs").fetchone()
    bad=requests.post(client.API+"/native/archive",json=[
        {"kind":"作物分类","detail":{},"source":"fixture"},{"kind":"invalid"}],timeout=10)
    assert bad.status_code==400 and db.execute("SELECT count(*) FROM runs").fetchone()==prior
    tools=client.API.removesuffix("/api")+"/tools/"
    validation=requests.post(tools+"validate",timeout=20).json()
    assert len(validation["folds"])==4
    assert sum(f["count"] for f in validation["folds"])==validation["count"]==validation["metrics"]["count"]
    assert sum(sum(row.values()) for row in validation["matrix"].values())==validation["count"]
    upload=dict(data={"kind":"地块"},files={"file":("field.geojson",json.dumps(geometry))},timeout=10)
    field=requests.post(tools+"add",**upload)
    field.raise_for_status()
    assert requests.post(tools+"add",**upload).status_code==400
    mid=field.json()["id"]
    assert requests.get(tools+"material/"+str(mid),timeout=5).json()==geometry
    args=dict(image=1,material=mid,mode="光谱",bands=[1,2,3,4],cuts=[0,.25,.5],archive=True)
    for index in range(5):
        result=requests.post(tools+"analyze",json=dict(args,index=index),timeout=10)
        result.raise_for_status()
        stats=json.loads(result.headers["X-Analysis"])
        assert stats["valid"]==sum(stats["counts"])==256
        if index==1:assert stats["counts"]==[0,0,0,256]
    assert requests.post(tools+"analyze",json=dict(args,index=1,bands=[1,2,3,1]),timeout=5).status_code==400
    def review(**data):
        return requests.post(tools+"reviews",json=dict(image=1,**data),timeout=5)
    assert review(x=16,y=0,note="越界").status_code==400
    note=review(x=2,y=3,note="检查屋顶").json()[0]
    assert note[1:]==[2,3,"检查屋顶"] and review(remove=note[0]).json()==[]
    quality=requests.post(tools+"quality",files={"prediction":("a.png",png),"reference":("b.png",png)},
                          data={"minimum":2,"radius":0},timeout=5)
    assert json.loads(quality.headers["X-Quality"])[0][0]==1
    grid=np.ones((16,16),np.uint8)*255
    def route(blocks):
        result=requests.post(client.API+"/lab/road",params=dict(sx=1,sy=7,ex=14,ey=7,blocks=blocks,radius=0,color=1),
                             data=client.png(grid),timeout=5)
        return list(map(float,result.headers["X-Network"].split(",")))
    assert route("7 7")[6]>13 and route(" ".join(f"7 {y}" for y in range(16)))[6]==-1
    line=dict(type="LineString",coordinates=[[10.1,10.2],[10.8,10.2]])
    road_id=requests.post(tools+"add",files={"file":("road.json",json.dumps(line))},data={"kind":"道路"},timeout=5).json()["id"]
    requests.post(tools+"roads",json={"image":1,"material":road_id},timeout=5).raise_for_status()
    pair=requests.post(client.API+"/native/pair",json={"grid":1,"source":2},timeout=20)
    pair.raise_for_status()
    assert client.binary("geo",pair.content)["bands"]==4
    assert post("weekly",[[None,1,2,3,None,5,6,7]])==[[1,1,2,3,4,5,6,7]]
    grades=requests.post(client.API+"/native/grade",params=dict(cuts="[0,1,2]"),
                         data=np.array([-1,0,1,2,np.nan],"<f4").tobytes(),timeout=10)
    assert list(grades.content)==[0,1,2,3,255]
    assert json.loads(grades.headers["X-Counts"])==[1,1,1,1]
    metrics=post("ols",[[0,0,1,False],[0,1,2,False],[1,0,3,False],[1,1,4,True]])
    assert metrics["mae"]<1e-8
    items=[dict(id=str(i),x=[i/10,i/10],label="A" if i<2 else "B",test=i==4,
                **{"yield":None}) for i in range(5)]
    assert post("fit",{"plots":items,"mode":"class"})[0]["label"]=="B"
    plots=[{"id":str(i),"x":[i/20,i/20+.1],"label":"A" if i<5 else "B","yield":100+i} for i in range(10)]
    plots.append({"id":"T","x":[.05,.15],"label":"","yield":None})
    payload={"mode":"joint","compare":True,"plots":plots}
    model=post("fit",payload)[0]
    assert model==post("fit",payload)[0]
    assert model["forest"]==model["weighted"]==model["label"]=="A"
    assert model["yield"] is None and 100<=model["ridge"]<=104
    assert model["peak"]==.15 and model["mean"]==.1
    barley=[dict(site="S",variety="V",year=year,**{"yield":value}) for year,value in [(1932,12),(1931,10)]]
    assert post("barley",barley)==[["S","V",10,12,-2]]
    assert requests.post(client.API+"/native/barley",json=barley[:1],timeout=5).status_code==400
    # A pre-existing interrupted run must become terminal before a new valid job.
    for _ in range(100):
        if db.execute("SELECT status FROM runs WHERE id=1").fetchone()[0]=="失败":break
        time.sleep(.1)
    else:raise AssertionError("No recovery")
    with db:
        db.execute("INSERT INTO products VALUES('NAIP',?,'',1)",(client.PRODUCTS["2021-08-18"]+"-Ames A",))
    job=post("enqueue",dict(kind="下载",args=["Ames A","2021-08-18"]))["id"]
    for _ in range(100):
        status,detail=db.execute("SELECT status,detail FROM runs WHERE id=?",(job,)).fetchone()
        if status=="完成":break
        time.sleep(.1)
    assert status=="完成" and json.loads(detail)["入库影像"]==1
    post("rename",dict(id=job,code="TEST-1"))
    post("delete",dict(id=job))
    assert db.execute("SELECT count(*) FROM images").fetchone()==(2,)
    assert not db.execute("SELECT 1 FROM runs WHERE id=?",(job,)).fetchone()
    def desk(op,body):
        r=requests.post("http://127.0.0.1:18080/desk/"+op,json=body,timeout=30)
        r.raise_for_status()
        return r.json()
    assert len(desk("search",{"bbox":[9.9,10.1,10.6,11.1]}))==2
    assert desk("search",{"bbox":[0,0,1,1]})==[]
    assert desk("check",{})["foreign"]==0
    assert len(desk("check",{})["events"])>=2
    backup=desk("backup",{})["file"]
    filename=Path(db.execute("PRAGMA database_list").fetchone()[2]).parent/"backups"/Path(backup).name
    with closing(sqlite3.connect(filename)) as saved:
        assert saved.execute("PRAGMA quick_check").fetchone()[0]=="ok"
    csv=(root/"web/templates/plots.csv").read_bytes()
    response=requests.post("http://127.0.0.1:18080/desk/farm",data=csv,timeout=20)
    assert len(response.json()["rows"])==2
    with MemoryFile() as mem:
        with mem.open(driver="GTiff",width=16,height=16,count=5,dtype="uint8",
                      crs="EPSG:4326",transform=from_origin(10,11,.0625,.0625)) as raster:
            raster.write(np.full((5,16,16),12,np.uint8))
        raw=mem.read()
    result=requests.post(client.API+"/catalog",files={"image":("five.tif",raw,"image/tiff")},
                         data={"name":"five","area":"test","date":"2021-01-01"},timeout=10)
    result.raise_for_status()
    image=result.json()["image_id"]
    assert desk("search",{})[0]["bands"]==5
    assert db.execute("SELECT original FROM images WHERE id=?",(image,)).fetchone()[0]==raw
    deleted=requests.delete(client.API+"/catalog/"+str(image),timeout=10)
    deleted.raise_for_status()
    assert desk("check",{})["indexed"]==2
    base="http://127.0.0.1:18080/desk/"
    meta=dict(ids=[1],source="test",version="1")
    def label():
        return requests.post(base+"labels",files={"kind":(None,"道路提取"),"meta":(None,json.dumps(meta)),
            "mask":("test.png",png)},timeout=10)
    meta["ids"]=[999]
    assert label().status_code==400
    assert db.execute("SELECT count(*) FROM samples").fetchone()[0]==0
    meta["ids"]=[1]
    sample=label().json()["id"]
    assert db.execute("SELECT image FROM links WHERE sample=?",(sample,)).fetchone()==(1,)
    requests.delete(base+"labels/"+str(sample),timeout=10).raise_for_status()
    assert not db.execute("SELECT * FROM links").fetchall()
    with db:
        job=db.execute("INSERT INTO runs(kind,params,status,result) VALUES('道路提取','[1]','完成',?)",(png,)).lastrowid
    url=base+"report/S"+str(job)
    assert requests.post(url,files={"roi":(None,"[[0,0]]")},timeout=10).status_code==400
    result=requests.post(url,files={"roi":(None,"[[0,0],[8,0],[8,8],[0,8]]"),"truth":("test.png",png)},timeout=10)
    result.raise_for_status()
    link=base+"report/"+str(result.json()["id"])
    report=requests.get(link,timeout=10).content.decode()
    assert "IoU 1.0000" in report and "16 / 有效 81" in report and "<svg" in report
    assert "分区覆盖率" in report and "MCC 1.0000" in report
    with db:
        db.execute("INSERT INTO runs(kind,params,status,detail) VALUES('道路提取','[2]','失败','test')")
    assert post("latest",dict(kind="道路提取"))["success"]==job
    assert [row[1] for row in post("jobs",dict(kind="道路提取",status="完成",query=f"s{job}"))]==[job]
    metrics=post("performance",{})
    assert metrics["workers"]==8 and any(row["kind"]=="地块模型拟合" for row in metrics["rows"])
    scores=post("classification",[[3,1],[1,3]])
    assert scores["macroF1"]==.75 and scores["rows"][0]["confused"]==1
    key=post("archive",[dict(kind="公开分类实验",source="<b>q</b>",detail=dict(labels=[1,2],matrix=[[3,1],[1,3]]))])[0]
    layers=post("layers",{})
    assert ["道路提取",job,"1"] in layers and all(row[0] not in ("作物分类","作物估产") for row in layers)
    assert post("projects",{})==[]
    page=requests.get(base+"farm-report/S"+str(key),timeout=10).content.decode()
    assert "0.7500" in page and "&lt;b&gt;q&lt;/b&gt;" in page and "<b>q</b>" not in page
    requests.delete(link,timeout=10).raise_for_status()
    assert requests.get(link,timeout=10).status_code==404
    with db:
        db.execute("INSERT INTO images(id,name,area,captured,original,preview) VALUES(3,'third','A','2024-03-01',?,?)",(raw,png))
    farm=dict(ids=[1,2,3],year=2024,bands=[1,4],plot=mid,season="第一季",source="test",version="1",
              crop="小麦",unit="公斤/亩",raw=300,useLibrary=True)
    response=requests.post(base+"labels",files={"kind":(None,"作物估产"),"meta":(None,json.dumps(farm))},timeout=10)
    assert response.ok,response.text
    row=requests.get(base+"labels",timeout=5).json()[0]
    assert row["label"]==4500 and row["plot"]==mid
    requests.delete(base+"labels/"+str(row["id"]),timeout=5).raise_for_status()
    polygon=requests.post(tools+"boundary",json=dict(image=1,points=[[0,0],[16,0],[16,16],[0,16]]),timeout=10).json()
    assert polygon["coordinates"][0]==[[10,11],[11,11],[11,10],[10,10],[10,11]]
    assert "<svg" in validation["chart"]
    data=dict(red="3",green="2",blue="1",name="custom.tif",area="demo",date="2025-03-12")
    imported=requests.post(client.API+"/catalog",files={"image":("custom.tif",raw)},data=data,timeout=10)
    assert imported.ok,imported.text
    assert requests.get(client.API+"/catalog/"+str(imported.json()["image_id"])+"/original",timeout=10).content==raw
    print("Native integration checks passed")

with tempfile.TemporaryDirectory() as folder,closing(sqlite3.connect(Path(folder)/"catalog.sqlite3")) as db:
    db.executescript("""CREATE TABLE runs(id INTEGER PRIMARY KEY AUTOINCREMENT,kind TEXT,params TEXT,status TEXT,detail TEXT,result BLOB);
    INSERT INTO runs(kind,params,status) VALUES('变化监测','[99,100]','运行中');""")
    process=subprocess.Popen([root/"build/Release/remote_backend.exe"],cwd=root,
        env=dict(os.environ,REMOTE_TEST_PORT="1",REMOTE_SENSING_DATA_DIR=folder))
    try:check(process,db)
    finally:process.terminate();process.wait(timeout=10)
