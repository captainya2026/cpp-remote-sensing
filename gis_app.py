from pathlib import Path
import io
import json
import datetime
import sqlite3

import numpy as np
import rasterio
from rasterio.io import MemoryFile
from rasterio.features import rasterize
from rasterio.warp import transform_geom, reproject, Resampling
import requests
from scipy import ndimage
import streamlit as st
from PIL import Image

ROOT = Path(__file__).resolve().parent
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
if mode in ("studio","building","road","downloads","samples","cropland","changes","crop-type","yield","jobs","layers"):
    from survey_panel import panel
    @st.cache_resource
    def resume_surveys():
        from survey_engine import recover
        import threading
        worker=threading.Thread(target=recover,daemon=True)
        worker.start()
        return worker
    resume_surveys()
    try:
        panel(mode)
    except Exception as error:
        st.error(str(error))
    st.stop()
if mode not in MODES: mode="assets"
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
def mask_from_file(label):
    f=st.file_uploader(label,type=["png","bmp","tif","tiff"],key=label)
    if not f:st.stop()
    arr=np.array(Image.open(f).convert("L"))
    if not np.isin(arr,[0,255]).all():raise ValueError("请使用 0/255 二值掩膜。")
    return arr>0
def stats(mask,ref):
    tp=np.sum(mask & ref);fp=np.sum(mask & ~ref);fn=np.sum(~mask & ref)
    return {key:round(tp/d,4) if d else None for key,d in [("IoU",tp+fp+fn),("Precision",tp+fp),("Recall",tp+fn)]}
from road_core import extract_roads

def route(grid,start,end):
    from collections import deque
    if not grid[start] or not grid[end]:return []
    parent={start:None};queue=deque([start])
    while queue:
        node=queue.popleft()
        if node==end:
            path=[]
            while node is not None:path.append(node);node=parent[node]
            return path[::-1]
        y,x=node
        for k in [(y-1,x),(y+1,x),(y,x-1),(y,x+1)]:
            if 0<=k[0]<grid.shape[0] and 0<=k[1]<grid.shape[1] and grid[k] and k not in parent:
                parent[k]=node;queue.append(k)
    return []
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
    if mode=="import":
        st.caption("导入原始多波段 GeoTIFF，选择用于预览和 RGB 模型的波段。支持单文件 64 MB、1600 万像素以内。")
        f=st.file_uploader("GeoTIFF",type=["tif","tiff"])
        if not f:return
        blob=f.getvalue()
        if len(blob)>64*1024*1024:raise ValueError("文件超过 64 MB。")
        with MemoryFile(blob) as m,m.open() as src:
            if src.driver!="GTiff" or src.width*src.height>16000000:raise ValueError("类型或尺寸超出范围。")
            st.write("波段",src.count,"坐标系",str(src.crs),"像元尺寸",src.res)
            bands=[st.selectbox(label,list(src.indexes),index=min(k,src.count)-1) for label,k in zip(["红色显示波段","绿色显示波段","蓝色显示波段"],[1,2,3])]
            area=st.text_input("样区",max_chars=80)
            date=st.date_input("采集日期",value=None)
            if st.button("保存原始多波段影像"):
                rgb=[]
                for k in bands:
                    a=src.read(k,masked=True).astype("float32").filled(np.nan)
                    valid=a[np.isfinite(a)]
                    if not len(valid):raise ValueError("该波段没有有效像素。")
                    lo,hi=np.percentile(valid,[2,98])
                    rgb.append(np.nan_to_num(np.clip((a-lo)/max(hi-lo,0.00001),0,1)*255).astype("uint8"))
                png=save_png(np.stack(rgb,-1))
                with sqlite3.connect(ROOT/"data"/"catalog.sqlite3",timeout=15) as catalog:
                    catalog.execute("INSERT INTO images(id,name,area,captured,original,preview) SELECT last_id+1,?,?,?,?,? FROM catalog_ids WHERE kind='image'",(f.name,area,date.isoformat() if date else "",blob,png))
                st.success("原始波段与显示预览均已登记。")
        return
    if mode=="assets":
        page=st.radio("资料管理",["已有资料","上传资料","在影像上绘制"],horizontal=True)
        if page=="已有资料":
            records={r[0]:r[1:] for r in db.execute("SELECT id,kind,name FROM materials ORDER BY id DESC")}
            if not records:
                st.info("资料库为空，可选择上传资料或在影像上绘制。")
                return
            mid=st.selectbox("选择参考文件",list(records),format_func=lambda i:" · ".join(records[i]))
            kind,name=records[mid]
            data=db.execute("SELECT content FROM materials WHERE id=?",(mid,)).fetchone()[0]
            if kind=="参考掩膜":st.image(data,width=360)
            else:st.caption(f"包含 {len(geometry(data))} 个几何对象")
            st.download_button("下载 "+name,data,file_name=name)
            return
        if page=="上传资料":
            kind=st.selectbox("资料类型",["保护区","道路","地块","参考掩膜"])
            f=st.file_uploader("经纬度 GeoJSON 或黑白参考 PNG",type=["png"] if kind=="参考掩膜" else ["geojson","json"])
            if f and st.button("登记资料"):
                data=f.getvalue()
                if kind=="参考掩膜":
                    if not np.isin(np.asarray(Image.open(io.BytesIO(data)).convert("L")),[0,255]).all():raise ValueError("参考掩膜需要为黑白二值图。")
                else:
                    from shapely.geometry import shape
                    gs=[shape(g) for g in geometry(data)]
                    allowed=["LineString","MultiLineString"] if kind=="道路" else ["Polygon","MultiPolygon"]
                    if not gs or any(g.is_empty or not g.is_valid or g.geom_type not in allowed or g.bounds[0]<-180 or g.bounds[2]>180 or g.bounds[1]<-90 or g.bounds[3]>90 for g in gs):raise ValueError("几何类型、范围或拓扑无效。")
                db.execute("INSERT INTO materials(name,kind,content) VALUES(?,?,?)",(f.name,kind,data));db.commit();st.success("已登记")
            return
    if mode=="quality":
        a=mask_from_file("预测掩膜")
        n=st.number_input("最小连通面积（像素）",1,100000,8)
        radius=st.slider("闭运算半径（像素）",0,8,0)
        b=ndimage.binary_closing(a,iterations=radius) if radius else a
        ids,count=ndimage.label(b,np.ones((3,3)))
        b=(ids>0)&(np.bincount(ids.ravel())[ids]>=n)
        left,right=st.columns(2)
        left.image(a.astype("uint8")*255,caption="原始掩膜")
        with right:view_mask(b,"修整后掩膜")
        ref=mask_from_file("可选：精度评估参考掩膜")
        if ref.shape!=a.shape:raise ValueError("参考掩膜尺寸不同。")
        st.table({"处理前":stats(a,ref),"处理后":stats(b,ref)})
        return
    items=get("/api/catalog").json()
    if not items:st.info("请先登记影像。");return
    item=st.selectbox("影像库",items,format_func=lambda i:f"#{i['image_id']} · {i['name']}")
    with MemoryFile(asset(item)) as mem,mem.open() as ds:
        st.caption(f"{ds.driver} · {ds.width} × {ds.height} · {ds.count} 波段 · {ds.crs or '无空间参考'}")
        if mode=="assets":
            st.json({"范围":list(ds.bounds),"像元尺寸":ds.res,"波段":ds.descriptions,"无效值":ds.nodatavals})
            if ds.crs and st.checkbox("在影像上绘制保护区或地块"):
                import base64
                import streamlit.components.v1 as components
                from rasterio.warp import calculate_default_transform
                # Display a north-up geographic preview so pixel clicks map to longitude/latitude.
                affine,w,h=calculate_default_transform(ds.crs,"EPSG:4326",ds.width,ds.height,*ds.bounds)
                factor=max(w/720,h/550,1)
                from affine import Affine
                w=max(1,round(w/factor));h=max(1,round(h/factor))
                affine=affine*Affine.scale(factor)
                preview=np.asarray(Image.open(io.BytesIO(get(item["preview_url"]).content)).convert("RGB"))
                dest=np.zeros((h,w,3),dtype="uint8")
                for k in range(3):
                    reproject(preview[:,:,k],dest[:,:,k],src_crs=ds.crs,src_transform=ds.transform,
                              dst_crs="EPSG:4326",dst_transform=affine,resampling=Resampling.nearest)
                encoded=base64.b64encode(save_png(dest)).decode()
                settings=json.dumps([affine.a,affine.c,affine.e,affine.f])
                components.html(f"""<p>依次点击边界顶点，下载后可在本页登记。</p>
                <canvas id="map" width="{w}" height="{h}" style="max-width:100%;cursor:crosshair"></canvas>
                <div><button id="undo">撤回一点</button> <button id="save" disabled>下载边界 GeoJSON</button></div>
                <script>const c=document.getElementById('map'),ctx=c.getContext('2d'),points=[],img=new Image();
                const [dx,west,dy,north]={settings};
                function draw(){{ctx.drawImage(img,0,0);ctx.beginPath();for(const [x,y] of points)ctx.lineTo(x,y);
                ctx.closePath();ctx.fillStyle='#39ac7350';ctx.fill();ctx.strokeStyle='#ffd33c';ctx.lineWidth=2;ctx.stroke();save.disabled=points.length<3;}}
                img.onload=draw;img.src='data:image/png;base64,{encoded}';
                c.onclick=e=>{{const r=c.getBoundingClientRect();points.push([(e.clientX-r.left)*c.width/r.width,(e.clientY-r.top)*c.height/r.height]);draw();}};
                undo.onclick=()=>{{points.pop();draw();}};
                save.onclick=()=>{{const ring=points.concat([points[0]]).map(([x,y])=>[west+x*dx,north+y*dy]);
                const a=document.createElement('a');a.href=URL.createObjectURL(new Blob([JSON.stringify({{type:'Polygon',coordinates:[ring]}})]));
                a.download='survey-boundary.geojson';a.click();setTimeout(()=>URL.revokeObjectURL(a.href),500);}};</script>""",height=h+120)
            return
        if ds.width*ds.height>16000000:raise ValueError("专题实验目前支持 1600 万像素以内影像。")
        if mode=="fence":
            polygons=shapes(ds,"保护区")
            boundary=rasterize(polygons,out_shape=(ds.height,ds.width),transform=ds.transform).astype(bool)
            tasks=[t for t in get("/api/tasks").json() if t["image_id"]==item["image_id"] and t.get("result_url") and t["requested_threshold"]=="buildings"]
            if not tasks:st.info("请选择已有建筑提取结果的地理影像。");return
            task=st.selectbox("建筑任务",tasks,format_func=lambda t:f"#{t['task_id']}")
            mask=np.asarray(Image.open(io.BytesIO(get(task["result_url"]).content)).convert("L"))>0
            if mask.shape!=boundary.shape:raise ValueError("网格不一致。")
            cross=mask & boundary
            view_mask(cross,"保护区内建筑")
            ids,count=ndimage.label(cross,np.ones((3,3)))
            numbers=np.bincount(ids.ravel())[1:]
            st.table([{"图斑":i+1,"重叠像素":int(n)} for i,n in enumerate(numbers)])
            result={"任务":task["task_id"],"重叠像素":int(cross.sum()),"图斑":int(count)}
            if ds.crs.is_projected:
                unit,scale=ds.crs.linear_units_factor
                result["投影平面面积（平方米）"]=float(cross.sum()*abs(ds.transform.determinant)*scale**2)
            st.json(result)
            report(item,"保护区核查",result)
            return
        if mode=="review":
            st.image(get(item["preview_url"]).content,width=600)
            x=st.number_input("图斑列号（从 0 开始）",0,ds.width-1)
            y=st.number_input("图斑行号",0,ds.height-1)
            note=st.text_input("核查意见")
            if note.strip() and st.button("保存位置与意见"):
                db.execute("INSERT INTO notes(image_id,x,y,note) VALUES(?,?,?,?)",(item["image_id"],x,y,note.strip()));db.commit()
            st.table([dict(zip(["列","行","意见"],r)) for r in db.execute("SELECT x,y,note FROM notes WHERE image_id=?",(item["image_id"],))])
            return
        if mode=="pair":
            choices=[i for i in items if i["image_id"]!=item["image_id"]]
            if not choices:st.info("请再登记一期影像。");return
            other=st.selectbox("待对齐影像",choices,format_func=lambda i:i["name"])
            with MemoryFile(asset(other)) as m,m.open() as src:
                if not ds.crs or not src.crs:raise ValueError("两期均需有空间参考。")
                from rasterio.warp import transform_bounds
                bounds=transform_bounds(src.crs,ds.crs,*src.bounds)
                if (bounds[0]>=ds.bounds.right or bounds[2]<=ds.bounds.left or
                    bounds[1]>=ds.bounds.top or bounds[3]<=ds.bounds.bottom):
                    raise ValueError("两幅影像没有公共覆盖范围。")
                if st.button("重投影到当前影像网格"):
                    with MemoryFile() as out:
                        profile=src.profile.copy()
                        profile.update(driver="GTiff",width=ds.width,height=ds.height,crs=ds.crs,transform=ds.transform)
                        with out.open(**profile) as dst:
                            for k in src.indexes:reproject(rasterio.band(src,k),rasterio.band(dst,k),resampling=Resampling.nearest)
                        st.download_button("下载对齐后的 GeoTIFF",out.read(),"aligned.tif")
            return
        if mode=="roads":
            st.caption("按已登记的道路中心线生成参考范围，模拟栅格中的通断。仅用于课堂实验。")
            source=st.radio("路网来源",["影像模型提取","道路矢量"])
            from affine import Affine
            scale=max(1,int(np.ceil(max(ds.width,ds.height)/320)))
            size=(int(np.ceil(ds.height/scale)),int(np.ceil(ds.width/scale)))
            transform=ds.transform*Affine.scale(scale)
            if source=="道路矢量":
                road=rasterize(shapes(ds,"道路"),out_shape=size,transform=transform,all_touched=True).astype(bool)
            else:
                st.caption("Deepness Roads Segmentation · 训练尺度约 0.21 米/像素。请核查模型预测的道路连通性。")
                mask=extract_roads(get(item["preview_url"]).content)
                view_mask(mask,"模型道路掩膜")
                road=np.asarray(Image.fromarray(mask).resize((size[1],size[0]),Image.Resampling.NEAREST))
            view_mask(road,"道路参考范围")
            st.caption("输入参考图上的列、行。左上角为 0,0。")
            coords=[st.number_input(t,0,(size[1] if j%2==0 else size[0])-1) for j,t in enumerate(["起点列","起点行","终点列","终点行"])]
            blocks=st.text_area("阻断网格（每行一对 列,行）")
            if st.button("比较绕行方案"):
                grid=road.copy()
                for line in blocks.splitlines():
                    x,y=map(int,line.split(","))
                    if not 0<=x<size[1] or not 0<=y<size[0]:raise ValueError("阻断点越界。")
                    grid[y,x]=False
                start=(coords[1],coords[0]);end=(coords[3],coords[2])
                base=route(road,start,end);path=route(grid,start,end)
                st.write("原始步数",len(base)-1 if base else "不可达","阻断后步数",len(path)-1 if path else "不可达")
                rgb=np.repeat((road.astype("uint8")*160)[:,:,None],3,axis=2)
                rgb[road & ~grid]=[230,65,50]
                for pos in path:rgb[pos]=[30,220,110]
                st.image(rgb,caption="红：阻断，绿：模拟通行路径")
            return
        if mode=="scenes":
            st.caption("适用于与 EuroSAT 接近的 Sentinel-2 RGB 影像。按原始网格提取完整 64×64 窗口。")
            if ds.count<3 or ds.dtypes[0]!="uint8":raise ValueError("请使用 8 位 RGB 影像。")
            if st.button("按窗口分类"):
                rows=[]
                for y in range(0,ds.height-63,64):
                    for x in range(0,ds.width-63,64):
                        from rasterio.windows import Window
                        arr=ds.read([1,2,3],window=Window(x,y,64,64)).transpose(1,2,0)
                        r=requests.post(API+"/api/images/land-cover",files={"image":("tile.png",save_png(arr))},timeout=60);r.raise_for_status()
                        pred=r.json()["predictions"][0];rows.append({"列":x,"行":y,**pred})
                st.dataframe(rows)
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
        op=st.selectbox("指数",["ExG","NDVI","NDWI"])
        if ds.count<2:raise ValueError("需要多个光谱波段。")
        def band(label,default):
            return ds.read(st.selectbox(label,list(ds.indexes),index=min(default,ds.count)-1),masked=True).astype("float32").filled(np.nan)
        if op=="ExG":
            r=band("红",1);g=band("绿",2);b=band("蓝",3)
            def calc(sl):return 2*g[sl]-r[sl]-b[sl]
        else:
            if not st.checkbox("已从影像元数据确认近红外波段"):st.stop()
            a=band("近红外" if op=="NDVI" else "绿",4 if op=="NDVI" else 2)
            b=band("红" if op=="NDVI" else "近红外",1 if op=="NDVI" else 4)
            def calc(sl):
                den=a[sl]+b[sl]
                return np.divide(a[sl]-b[sl],den,out=np.full_like(den,np.nan),where=den!=0)
        values=calc(slice(None))
        if st.checkbox("限定地块范围"):
            field=rasterize(shapes(ds,"地块"),out_shape=values.shape,transform=ds.transform).astype(bool)
            values[~field]=np.nan
        valid=np.isfinite(values)
        if not valid.any():raise ValueError("范围内无有效像元。")
        thresholds=st.text_input("三个递增分级阈值", "0,25,75" if op=="ExG" else "0,0.25,0.5")
        cuts=np.array(list(map(float,thresholds.split(","))))
        if len(cuts)!=3 or not np.all(np.diff(cuts)>0):raise ValueError("请填写三个递增阈值。")
        classes=np.digitize(values,cuts)
        palette=np.array([[190,150,95],[220,205,128],[126,177,104],[40,119,84]],dtype="uint8")
        rgb=palette[classes];rgb[~valid]=[224,230,235]
        st.image(rgb,width=540,caption="由浅褐至深绿为一至四级，灰色为无效或范围外。")
        counts=np.bincount(classes[valid],minlength=4)
        st.table([{"等级":i+1,"像素":int(n),"占比":f"{n/counts.sum():.2%}"} for i,n in enumerate(counts)])
        report(item,op+"分级统计",{"阈值":cuts.tolist(),"各级像素":counts.tolist(),"有效像素":int(valid.sum())})
        st.download_button("下载分级图",save_png(rgb),"classes.png")
try:run()
except Exception as error: st.error(str(error))
finally: db.close()
