import io
import json
import numpy as np
from PIL import Image
import streamlit as st
import survey_engine as e
from case_view import read

COLORS={"建筑物提取":"#ef775d","耕地提取":"#58bd71","道路提取":"#2996ee"}

def projects(db):
    db.execute("""CREATE TABLE IF NOT EXISTS projects(
        id INTEGER PRIMARY KEY AUTOINCREMENT,name TEXT NOT NULL,
        image INTEGER REFERENCES images(id) ON DELETE CASCADE,jobs TEXT NOT NULL)""")
    return list(db.execute("SELECT * FROM projects ORDER BY id DESC"))

def submit(db,name,i,kinds):
    jobs={}
    with db:
        db.execute("CREATE TABLE IF NOT EXISTS building_cases(task INTEGER PRIMARY KEY REFERENCES tasks(id) ON DELETE CASCADE)")
        pid=db.execute("INSERT INTO projects(name,image,jobs) VALUES(?,?,?)",(name,i,"{}")).lastrowid
    for k in kinds:
        try:
            if k=="建筑物提取":
                r=e.requests.post(f"{e.API}/catalog/{i}/tasks?threshold=buildings",timeout=20)
                r.raise_for_status()
                tid=r.json()["task_id"]
                with db:db.execute("INSERT INTO building_cases VALUES(?)",(tid,))
            else:
                tid=e.enqueue(db,k,[i])
            jobs[k]=tid
        except Exception as exc:
            jobs[k]=str(exc)
        with db:db.execute("UPDATE projects SET jobs=? WHERE id=?",(json.dumps(jobs,ensure_ascii=False),pid))
    return pid

def display(db,p):
    pid=p["id"]
    src=e.image(db,p["image"])
    base=Image.open(io.BytesIO(src["preview"])).convert("RGB")
    st.caption(f"{src['name']}　·　{base.width} × {base.height} px")
    jobs=json.loads(p["jobs"])
    active=False
    road_blob=None
    view=st.container()
    st.subheader("图层与分析结果")
    controls=st.container()
    tools=st.container()
    overlay=base.copy()
    with tools:

        opacity=controls.slider("结果不透明度",0,100,65,key=f"alpha{pid}")
        for k,tid in jobs.items():
            if isinstance(tid,str):
                st.error(k+"提交失败："+tid)
                continue
            row=read(db,k,tid)
            if not row:
                st.caption(k+" · 已删除")
                continue
            if row["status"] in ("排队","运行中","queued","running"):
                active=True
                st.info(k+" · 处理中")
                continue
            if not row["result"]:
                st.error(k+" · "+str(row["detail"]))
                continue
            if k=="道路提取":road_blob=row["result"]
            mask=Image.open(io.BytesIO(row["result"])).convert("L")
            if mask.size!=base.size:
                st.warning(k+"网格尺寸不一致")
                continue
            pct=100*np.count_nonzero(np.asarray(mask))/(mask.width*mask.height)
            color=COLORS[k]
            st.divider()
            st.markdown(f'<span style="color:{color}">●</span> {k}　<b>{pct:.3f}%</b>',unsafe_allow_html=True)
            if st.checkbox("显示"+k,True,key=f"{pid}{k}"):
                overlay.paste(color,(0,0,*base.size),mask)
            st.image(Image.composite(Image.blend(base,Image.new("RGB",base.size,color),0.75),base,mask),caption=k+" · 独立图层",width="stretch")
            with st.expander(k+"统计与掩膜下载",expanded=False):
                st.table([{"指标":key,"取值":str(v)} for key,v in json.loads(row["detail"]).items()])
                st.download_button("下载掩膜",row["result"],f"{pid}-{k}.png",key=f"dl{pid}{k}")
        st.caption("占比按整图像素计算，重叠处后绘制的图层在上。")
    with view:
        result=Image.blend(base,overlay,opacity/100)
        st.image(result,width="stretch")
        if src["area"]==e.MIXED:
            st.warning("样例南侧住宅存在漏检，田块边缘可能误判为道路。请关闭相应图层对照原图。")
        st.download_button("导出当前合成图",e.png(np.asarray(result)),f"project-{pid}.png")
    if not active:
        from analysis_lab import road_lab,measure
        st.divider()
        st.subheader("扩展实验")
        experiment=st.segmented_control("选择实验",["光谱与并行性能","道路与通断模拟"],key=f"lab{pid}")
        if experiment=="光谱与并行性能":measure(src,pid)
        if experiment=="道路与通断模拟":
            if road_blob:road_lab(base,road_blob,pid)
            else:st.info("该项目没有道路结果。")
        st.link_button("空间调查与精度报告",f"http://127.0.0.1:8080/survey?project={pid}")
    if active:
        @st.fragment(run_every=3)
        def progress():
            from contextlib import closing
            with closing(e.connect()) as conn:
                states=[read(conn,k,t) for k,t in jobs.items() if isinstance(t,int)]
            if not any(r and r["status"] in ("排队","运行中","queued","running") for r in states):
                st.rerun()
            st.caption("分析完成后自动更新。")
            if st.button("刷新已有图层"):st.rerun()
        progress()

def desk(db,items,describe):
    case=st.segmented_control("联合分析案例",["样例一 · 城乡三项提取","样例二 · 作物分类与估产"],default="样例一 · 城乡三项提取")
    if case=="样例二 · 作物分类与估产":
        from joint_farm import joint
        return joint(db)
    kinds=list(COLORS)
    st.caption("一幅影像一次提交，同时提取建筑物、耕地和道路。双期变化监测保留在案例实践。")
    allp=projects(db)
    st.caption("展开新建联合分析，可上传影像或从影像库选图。")
    with st.expander("新建联合分析",expanded=not allp):
        source=st.radio("影像来源",["模板案例","影像库","上传自己的影像"],horizontal=True)
        i=None
        if source=="模板案例":
            st.caption("美国艾姆斯 · NAIP 2021-08-18 · 1536 × 1152 · 农田、林地与住宅区。单期结果不区分作物品种。")
        elif source=="影像库":
            i=st.selectbox("选择影像",list(items),format_func=describe)
        else:
            file=st.file_uploader("航拍影像 · 最大 10 MB",type=["jpg","jpeg","png","bmp","webp","tif","tiff"])
            date=st.date_input("采集日期",value=None)
        name=st.text_input("项目名称",value="城乡用地联合调查" if source=="模板案例" else "",max_chars=72)
        st.write("本次运行 · "+"、".join(kinds))
        if st.button("创建项目并分析",type="primary",disabled=not kinds or not name.strip()):
            if source=="模板案例":i=e.download(db,e.MIXED,"2021-08-18")
            if source=="上传自己的影像":
                if not file or file.size>10485760:raise ValueError("请选择 10 MB 以内的影像")
                r=e.requests.post(e.API+"/catalog",files={"image":(file.name,file.getvalue(),file.type)},
                    data={"name":file.name,"date":str(date or ""),"area":""},timeout=60)
                r.raise_for_status()
                i=r.json()["image_id"]
            if not i:raise ValueError("请先选择影像")
            st.session_state["project"]=submit(db,name.strip(),i,kinds)
            st.rerun()
    if not allp:return
    table={p["id"]:p for p in allp}
    pid=st.selectbox("项目档案",list(table),format_func=lambda k:f"P{k} · {table[k]['name']}",key="project")
    st.caption("下方为所选项目已生成的成果。")
    display(db,table[pid])
    with st.expander("项目管理"):
        if st.button("移除项目分组，保留影像与任务"):
            with db:db.execute("DELETE FROM projects WHERE id=?",(pid,))
            st.rerun()
