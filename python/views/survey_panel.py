import streamlit as st
import services.survey_engine as engine
import json
from contextlib import closing

types=["建筑物提取","耕地提取","道路提取","变化监测","作物分类","作物估产"]
def panel(mode):
    with closing(engine.connect()) as db:
        items={r["id"]:dict(r) for r in db.execute("SELECT id,name,area,captured,code FROM images ORDER BY id DESC")}
        def describe(i):
            r=items[i]
            return f"{r['code'] or i} · {r['name']} · {r['captured']}"
        if mode=="studio":
            from views.studio import desk
            return desk(db,items,describe)
        def launch(kind,args):
            if st.button("提交"+kind):
                st.success(f"专题任务 S{engine.enqueue(db,kind,args)} 已登记")
        if mode=="layers":
            from views.case_view import layers
            return layers(db,items)
        if mode=="jobs":
            from views.task_list import jobs
            return jobs(db,items,types)
        if mode in ("crop-type","yield"):
            kind=types[4 if mode=="crop-type" else 5]
            from views.practice import practice
            selection=practice(mode,db)
            if selection=="模板案例" and mode=="yield":
                with st.expander("公开田间试验 · AGIcam 春小麦"):
                    raw=st.file_uploader("Spring_wheat_data.csv · Zenodo 17970104",type=["csv"])
                    if raw and st.button("按品种留出评估"):
                        from analysis.field_validation import wheat
                        result=wheat(raw.getvalue())
                        engine.native("archive",[dict(kind="小麦估产验证",source="AGIcam 2022",detail=result)])
                        st.json(result)
            if selection=="模板案例":return
            candidates={r["id"]:json.loads(r["meta"]) for r in db.execute("SELECT * FROM samples WHERE kind=?",(kind,))}
            if not candidates:return
            target=st.selectbox("预测样本",list(candidates),format_func=lambda i:f"{i} · 地块 {candidates[i]['plot']}")
            launch(kind,[target])
            return
        from views.case_view import workspace
        workspace(mode,db,items,describe)
