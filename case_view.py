import io
import json
import streamlit as st
from PIL import Image
import survey_engine as e

KINDS={"building":"建筑物提取","road":"道路提取","cropland":"耕地提取","changes":"变化监测"}

def render(db,kind,row):
    ids=json.loads(row["params"])
    images=[db.execute("SELECT name,preview FROM images WHERE id=?",(i,)).fetchone() for i in ids]
    for col,r in zip(st.columns(len(ids)),images):
        if r:col.image(r["preview"],caption=r["name"],width=300)
    mask=Image.open(io.BytesIO(row["result"])).convert("RGB")
    raw=mask
    change=kind=="变化监测"
    st.caption("橙色新增 · 蓝色减少 · 绿色共有" if change else "青色为提取区域，单独查看时白色为前景")
    view=st.radio("显示方式",["叠加","仅结果","仅原图"],horizontal=True)
    if images[0] and view!="仅结果":
        base=Image.open(io.BytesIO(images[0]["preview"])).convert("RGB").resize(mask.size)
        alpha=st.slider("图层透明度 (%)",0,100,35) if view=="叠加" else 100
        layer=mask if change else Image.new("RGB",mask.size,"#00e5cf")
        mask=Image.composite(Image.blend(base,layer,1-alpha/100),base,mask.convert("L").point(lambda p:255 if p else 0))
    st.image(mask)
    details=json.loads(row["detail"])
    from interpretation import explain
    explain(kind,raw,mask,details)
    if "复核提示" in details:st.warning(details.pop("复核提示"))
    st.write("　".join(f"{k}  {v}" for k,v in details.items()))
    st.download_button("下载结果 PNG",row["result"],f"{kind}-{row['id']}.png")

BUILD="""SELECT id,json_array(image_id) params,result,error detail,state status,white FROM tasks WHERE requested_threshold='buildings'"""
def read(db,kind,i):
    if kind=="建筑物提取":
        r=db.execute(BUILD+" AND id=?",(i,)).fetchone()
        if r and r["status"]=="completed":
            return dict(dict(r),detail=json.dumps({"建筑像素":r["white"]}))
        return r
    return db.execute("SELECT * FROM runs WHERE id=? AND kind=?",(i,kind)).fetchone()

def layers(db,items):
    options=[]
    for kind in KINDS.values():
        sql=BUILD.replace("result,error","NULL,error")+" AND state='completed' AND result IS NOT NULL ORDER BY id DESC" if kind=="建筑物提取" else "SELECT id,params FROM runs WHERE kind=? AND status='完成' AND result IS NOT NULL ORDER BY id DESC"
        for r in db.execute(sql,() if kind=="建筑物提取" else (kind,)):
            names=" → ".join(items.get(i,{}).get("name","原图已移除") for i in json.loads(r["params"]))
            options.append((kind,r["id"],names))
    if not options:
        st.info("尚无可展示的提取或变化图层")
        return
    kind,i,_=st.selectbox("选择图层",options,format_func=lambda t:f"{t[0]} · {t[2]} · #{t[1]}")
    row=read(db,kind,i)
    if row:render(db,kind,row)

def latest(db,kind):
    building=kind=="建筑物提取"
    sql=BUILD.replace("result,error","NULL,error") if building else "SELECT id,status FROM runs WHERE kind=?"
    if building:
        db.execute("CREATE TABLE IF NOT EXISTS building_cases(task INTEGER PRIMARY KEY REFERENCES tasks(id) ON DELETE CASCADE)")
        if db.execute("SELECT 1 FROM building_cases LIMIT 1").fetchone():
            sql+=" AND id IN (SELECT task FROM building_cases)"
    args=() if building else (kind,)
    head=db.execute(sql+" ORDER BY id DESC LIMIT 1",args).fetchone()
    if not head:return
    st.subheader("最近一次分析")
    if head["status"] in ("running","queued","排队","运行中"):
        @st.fragment(run_every=2)
        def poll():
            from contextlib import closing
            with closing(e.connect()) as conn:
                now=read(conn,kind,head["id"])
                if not now or now["status"] not in ("running","queued","排队","运行中"):st.rerun()
                st.info("正在处理，完成后自动显示结果")
        poll()
    elif head["status"] in ("failed","失败"):
        st.error(read(db,kind,head["id"])["detail"])
    else:
        render(db,kind,read(db,kind,head["id"]))
        return
    prev=db.execute(sql+(" AND state='completed'" if building else " AND status='完成'")+" ORDER BY id DESC LIMIT 1",args).fetchone()
    if prev:
        st.caption("上一次成功结果")
        render(db,kind,read(db,kind,prev["id"]))

def workspace(mode,db,items,describe):
    kind=KINDS[mode]
    template=st.radio("数据来源",["模板案例","上传自己的影像"],horizontal=True)=="模板案例"
    pair=mode=="changes"
    if mode=="cropland":st.caption("2021 年带坐标影像优先显示 FLAIR 与 ESA WorldCover 一致的耕地。其他影像仅作候选。候选耕地包含农业用地和翻耕地，排除葡萄园，休耕地无法单独识别。")
    if pair:st.caption("选择同一区域的两期带坐标 GeoTIFF，按日期先后比较共同有效区。")
    if template:
        area=st.selectbox("NAIP 教学样区",list(e.AREAS),index=0 if mode=="cropland" else 3)
        dates=list(e.PRODUCTS)
        days=[st.selectbox("前期",dates[:-1]),st.selectbox("后期",dates[1:],index=1)] if pair else [st.selectbox("采集日期",dates,index=0 if mode=="cropland" else 2)]
        st.caption("优先使用已入库的样例，缺失时自动下载。")
    else:
        with st.form("upload"):
            uploads=[]
            for label in (["前期","后期"] if pair else ["原图"]):
                file=st.file_uploader(label+" · 每幅最多 10 MB",type=["tif","tiff"] if pair else ["png","jpg","jpeg","webp","bmp","tif","tiff"])
                day=st.date_input(label+"采集日期",value=None)
                uploads.append((file,day))
            if st.form_submit_button("上传并选中"):
                if any(not f or f.size>10485760 or (pair and not d) for f,d in uploads):raise ValueError("请检查影像大小、数量和日期")
                if pair and uploads[0][1]>=uploads[1][1]:raise ValueError("后期日期须晚于前期")
                ids=[]
                for f,d in uploads:
                    r=e.requests.post(e.API+"/catalog",files={"image":(f.name,f.getvalue(),f.type)},data={"name":f.name,"area":"","date":str(d or "")},timeout=60)
                    r.raise_for_status()
                    ids.append(r.json()["image_id"])
                st.session_state[mode+"ids"]=ids
                st.rerun()
        defaults=st.session_state.get(mode+"ids",[])
        ids=[]
        if items:
            for j,name in enumerate(["前期影像","后期影像"] if pair else ["已入库影像"]):
                idx=list(items).index(defaults[j]) if j<len(defaults) and defaults[j] in items else 0
                ids.append(st.selectbox(name,list(items),index=idx,format_func=describe))
    if st.button("开始"+kind,type="primary",disabled=not template and not ids):
        if template:
            if pair and days[0]>=days[1]:raise ValueError("后期日期须晚于前期")
            ids=[e.download(db,area,d) for d in days]
        if mode=="building":
            response=e.requests.post(f"{e.API}/catalog/{ids[0]}/tasks?threshold=buildings",timeout=20)
            response.raise_for_status()
            with db:
                db.execute("CREATE TABLE IF NOT EXISTS building_cases(task INTEGER PRIMARY KEY REFERENCES tasks(id) ON DELETE CASCADE)")
                db.execute("INSERT INTO building_cases VALUES(?)",(response.json()["task_id"],))
        else:e.enqueue(db,kind,ids)
        st.rerun()
    latest(db,kind)
