from pathlib import Path
import io
import json
import datetime
import sqlite3

import numpy as np
import rasterio
from rasterio.io import MemoryFile
from rasterio.features import rasterize
from rasterio.warp import transform_geom
import requests
from services.survey_engine import binary
import streamlit as st
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
API = "http://127.0.0.1:8080"
MODES = {"fence":"按保护区核查建筑掩膜","import":"多波段影像导入","reports":"专题成果","assets":"样区与参考资料","ecology":"生态指数与地块统计","quality":"掩膜质检","roads":"道路与阻断模拟","review":"图斑复核","benchmark":"并行性能实验","pair":"双期空间对齐","scenes":"卫星场景窗口分类"}
st.set_page_config(page_title="遥感专题分析",layout="wide")
st.markdown("""<style>
.stApp {--primary-color:#006b6b; color:#153545; background:#fff;}
.stMainBlockContainer {padding:1.6rem clamp(1rem,3vw,2.25rem) 3rem;}
.stApp h2,.stApp h3 {color:#153545;font-size:1.15rem;}
.stApp [data-testid="stExpander"] details,.stApp [data-testid="stForm"] {border-color:#d7e5eb;}
.stApp button[kind="primary"] {background:#006b6b;border-color:#006b6b;color:white;}
.stApp button[kind="secondary"] {color:#005c5a;border-color:#b9d9da;font-size:.88rem;}
.stApp button[kind="secondary"]:hover {background:#def3f0;}
.stApp button:focus-visible {outline:3px solid #086baf;outline-offset:2px;}
.stApp [data-testid="stFileUploaderDropzone"] {background:#eff6f9;}
.stApp [data-testid="stCaptionContainer"] *,.stApp [data-testid="stCaptionContainer"] {color:#496574;}
</style>""",unsafe_allow_html=True)
mode = st.query_params.get("mode","assets")
def native_panel(name):
    from streamlit.components.v1 import iframe
    iframe(f"{API}/native.html?panel={name}",height=780,scrolling=True)

if mode in ("ecology","pair","downloads","samples","roads","review","quality","scenes","import","assets"):
    native_panel("materials" if mode=="assets" else mode)
    st.stop()
if mode in ("studio","building","road","cropland","changes","crop-type","yield","jobs","layers"):
    from views.survey_panel import panel
    try:
        panel(mode)
    except Exception as error:
        st.error(str(error))
    st.stop()
if mode not in MODES:
    native_panel("materials")
    st.stop()
st.title(MODES[mode])
if st.query_params.get("embed") != "true":
    st.link_button("返回遥感平台",API)
db = sqlite3.connect(ROOT/"data"/"survey.sqlite3")
db.execute("CREATE TABLE IF NOT EXISTS materials(id INTEGER PRIMARY KEY, name TEXT, kind TEXT, content BLOB, UNIQUE(name,kind))")
db.execute("CREATE TABLE IF NOT EXISTS notes(id INTEGER PRIMARY KEY, image_id INTEGER, x INTEGER,y INTEGER,note TEXT)")
db.execute("CREATE TABLE IF NOT EXISTS reports(id INTEGER PRIMARY KEY, created TEXT, image_id INTEGER, title TEXT, body TEXT)")
def report(item,title,result):
    if st.button("归档本次"+title):
        db.execute("INSERT INTO reports(created,image_id,title,body) VALUES(?,?,?,?)",
                   (datetime.datetime.now().isoformat(timespec="seconds"),item["image_id"],title,json.dumps(result,ensure_ascii=False)))
        db.commit()
        st.success("已保存到专题成果。")
def get(path):
    r=requests.get(API+path,timeout=30)
    r.raise_for_status()
    return r
def asset(item):
    return get(f"/api/catalog/{item['image_id']}/original").content
def save_png(image):
    buffer=io.BytesIO()
    Image.fromarray(image).save(buffer,format="PNG")
    return buffer.getvalue()
def view_mask(a,label):
    data=save_png(a.astype("uint8")*255)
    st.image(data,caption=label,width=480)
    st.download_button("下载"+label,data,label+".png")
def geometry(data):
    obj=json.loads(data)
    if obj.get("type")=="FeatureCollection": return [f["geometry"] for f in obj["features"]]
    if obj.get("type")=="Feature": return [obj["geometry"]]
    return [obj]
def shapes(ds,kind):
    rows=db.execute("SELECT name,content FROM materials WHERE kind=? ORDER BY name",(kind,)).fetchall()
    if not rows: st.info("请先在样区与参考资料中导入"+kind);st.stop()
    name=st.selectbox(kind,[r[0] for r in rows])
    if not ds.crs: st.warning("该影像缺少坐标参考。");st.stop()
    return [transform_geom("EPSG:4326",ds.crs,g) for g in geometry(dict(rows)[name])]
def packed(a,b):
    return save_png(np.stack((a,b,b),axis=-1).astype("uint8")*255)

def mask_operation(op,raw,**params):
    result=requests.post(API+"/api/native/"+op,data=raw,params=params,timeout=120)
    result.raise_for_status()
    return np.asarray(Image.open(io.BytesIO(result.content)))>0

def run():
    if mode=="reports":
        st.subheader("影像任务")
        images=get("/api/catalog").json()
        selected=st.selectbox("筛选登记影像",[None]+images,format_func=lambda i: f"#{i['image_id']} · {i['name']}" if i else "全部影像")
        for task in get("/api/tasks").json():
            if selected and task["image_id"]!=selected["image_id"]: continue
            with st.expander(f"任务 #{task['task_id']} · {task['name']} · {task['state']}"):
                st.json(task)
                if task.get("result_url"): st.link_button("打开结果掩膜",API+task["result_url"])
        st.subheader("网页调查")
        for row in get("/api/surveys").json():
            try: survey=json.loads(row["record"])
            except ValueError: continue
            if selected and selected["name"] not in survey.get("inputs",[]): continue
            with st.expander(survey["method"]+" · "+survey["time"]):
                st.write(survey["inputs"],survey["summary"],row["review"] or "待复核")
        st.link_button("编辑网页调查复核意见",API+"/archive.html")
        st.subheader("专题报告")
        for created,image_id,title,body in db.execute("SELECT created,image_id,title,body FROM reports ORDER BY id DESC"):
            if selected and image_id!=selected["image_id"]: continue
            with st.expander(f"{created} · #{image_id} · {title}"):
                st.json(json.loads(body))
        import pandas as pd
        table=pd.read_sql_query("SELECT * FROM reports ORDER BY id DESC",db)
        st.download_button("导出专题成果 CSV",table.to_csv(index=False).encode("utf-8-sig"),"surveys.csv")
        return
    items=get("/api/catalog").json()
    if not items:st.info("请先登记影像。");return
    item=st.selectbox("影像库",items,format_func=lambda i:f"#{i['image_id']} · {i['name']}")
    with MemoryFile(asset(item)) as mem,mem.open() as ds:
        st.caption(f"{ds.driver} · {ds.width} × {ds.height} · {ds.count} 波段 · {ds.crs or '无空间参考'}")
        if ds.width*ds.height>16000000:raise ValueError("专题实验目前支持 1600 万像素以内影像。")
        if mode=="fence":
            polygons=shapes(ds,"保护区")
            boundary=rasterize(polygons,out_shape=(ds.height,ds.width),transform=ds.transform).astype(bool)
            tasks=[t for t in get("/api/tasks").json() if t["image_id"]==item["image_id"] and t.get("result_url") and t["requested_threshold"]=="buildings"]
            if not tasks:st.info("请选择已有建筑提取结果的地理影像。");return
            task=st.selectbox("建筑任务",tasks,format_func=lambda t:f"#{t['task_id']}")
            mask=np.asarray(Image.open(io.BytesIO(get(task["result_url"]).content)).convert("L"))>0
            if mask.shape!=boundary.shape:raise ValueError("网格不一致。")
            cross=mask_operation("intersection",packed(mask,boundary))
            view_mask(cross,"保护区内建筑")
            regions=binary("regions",save_png(cross.astype("uint8")*255))
            count,numbers=regions["regions"],regions["areas"]
            if count>len(numbers):st.caption("仅列出前 10,000 个图斑。")
            st.table([{"图斑":i+1,"重叠像素":int(n)} for i,n in enumerate(numbers)])
            result={"任务":task["task_id"],"重叠像素":int(cross.sum()),"图斑":int(count)}
            if ds.crs.is_projected:
                unit,scale=ds.crs.linear_units_factor
                result["投影平面面积（平方米）"]=float(cross.sum()*abs(ds.transform.determinant)*scale**2)
            st.json(result)
            report(item,"保护区核查",result)
            return
        if mode=="benchmark":
            r=requests.post(API+"/api/images/exg-benchmark",files={"image":("input",asset(item))},timeout=60)
            r.raise_for_status()
            data=r.json()
            st.caption("C++ ExG 像元计算，耗时含工作线程的启动和回收。")
            st.table([{"模式":"单线程","毫秒":data["serial_ms"]},{"模式":str(data["threads"])+" 线程","毫秒":data["parallel_ms"]}])
            st.write("逐像素一致",data["identical"],"本次加速比",round(data["serial_ms"]/max(data["parallel_ms"],0.000001),3))
            report(item,"C++ 并行实验",data)
            return
try:run()
except Exception as error: st.error(str(error))
finally: db.close()
