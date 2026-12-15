import streamlit as st
import survey_engine as engine
from survey_engine import json,np,Image,io
from contextlib import closing

types=["建筑物提取","耕地提取","道路提取","变化监测","作物分类","作物估产"]
def panel(mode):
    with closing(engine.connect()) as db:
        items={r["id"]:dict(r) for r in db.execute("SELECT id,name,area,captured,code FROM images ORDER BY id DESC")}
        def describe(i):
            r=items[i]
            return f"{r['code'] or i} · {r['name']} · {r['captured']}"
        if mode=="studio":
            from studio import desk
            return desk(db,items,describe)
        def launch(kind,args):
            if st.button("提交"+kind):
                st.success(f"专题任务 S{engine.enqueue(db,kind,args)} 已登记")
        if mode=="downloads":
            st.caption("美国 NAIP 公共领域正射影像 · RGB 与近红外 · Microsoft Planetary Computer")
            area=st.selectbox("教学样区",list(engine.AREAS))
            st.write("西、南、东、北边界",engine.AREAS[area])
            date=st.selectbox("采集日期",list(engine.PRODUCTS))
            st.caption("产品编号 · "+engine.PRODUCTS[date])
            launch("下载",[area,date])
            st.button("刷新下载进度")
            for r in db.execute("SELECT id,params,status,detail FROM runs WHERE kind='下载' ORDER BY id DESC LIMIT 10"):
                label=" · ".join(json.loads(r["params"]))
                with st.expander(f"下载 S{r['id']} · {label} · {r['status']}"):
                    if r["detail"]:st.write(json.loads(r["detail"]))
                    if r["status"] in ("完成","失败") and st.button("移除下载记录，保留影像",key=f"drop-download-{r['id']}"):
                        with db:db.execute("DELETE FROM runs WHERE id=? AND kind='下载'",(r["id"],))
                        st.rerun()
            return
        if mode=="layers":
            from case_view import layers
            return layers(db,items)
        if mode=="jobs":
            from task_list import jobs
            return jobs(db,items,types)
        if mode=="samples":
            kind=st.selectbox("案例",types)
            records={r["id"]:r for r in db.execute("SELECT * FROM samples WHERE kind=? ORDER BY id DESC",(kind,))}
            action=st.radio("操作",["登记样本",f"已登记（{len(records)}）"],horizontal=True)
            if action!="登记样本":
                if not records:
                    st.info("该案例还没有标注记录。")
                    return
                n=st.selectbox("样本编号",list(records))
                r=records[n]
                meta=json.loads(r["meta"])
                st.table({"属性":["输入影像","采集日期","标注来源","版本","地块","标签"],
                    "内容":["、".join(items.get(i,{}).get("name",str(i)) for i in meta["ids"]),
                    "、".join(str(d or "未知") for d in meta["dates"]),meta["source"],str(meta["version"]),
                    str(meta.get("plot","—")),str(meta.get("label","参考掩膜"))]})
                if r["mask"]:st.image(r["mask"],caption="参考掩膜",width=360)
                with st.popover("删除样本"):
                    if st.button("确认删除样本 "+str(n)):
                        with db:db.execute("DELETE FROM samples WHERE id=?",(n,))
                        st.rerun()
                return
            ids=st.multiselect("按时间顺序勾选影像",list(items),format_func=describe)
            source=st.text_input("标注来源或调查记录号")
            version=st.text_input("标注版本","1")
            meta=dict(ids=ids,source=source,version=version,dates=[items[i]["captured"] for i in ids])
            mask=None
            if kind in types[:4]:
                file=st.file_uploader("参考二值掩膜",type=["png"])
                if not file:return
                mask=file.getvalue()
            else:
                with closing(engine.sqlite3.connect(engine.ROOT/"data/survey.sqlite3")) as gis:
                    plots={r[0]:r[1:] for r in gis.execute("SELECT id,name,content FROM materials WHERE kind='地块'")}
                if not plots:st.info("需要已登记的地块边界");return
                plot=st.selectbox("地块",list(plots),format_func=lambda k:plots[k][0])
                obj=json.loads(plots[plot][1])
                gs=[f["geometry"] for f in obj["features"]] if "features" in obj else [obj.get("geometry",obj)]
                meta.update(plot=plot,geometry=gs,year=st.number_input("年份",1900,2100,2025),season=st.text_input("季次","第一季"),bands=[st.number_input("红波段",1,100,1),st.number_input("近红外波段",1,100,4)])
                crop=st.text_input("实地作物名称（分类待预测可空）")
                meta.update(crop=crop,label=crop)
                if kind=="作物估产":
                    value=st.number_input("实测单产（待预测可空）",min_value=0.0,value=None)
                    unit=st.selectbox("单位",["kg/ha","吨/公顷","公斤/亩"])
                    meta.update(raw=value,unit=unit,label=None if value is None else value*{"kg/ha":1,"吨/公顷":1000,"公斤/亩":15}[unit])
            if st.button("登记样本"):
                if not ids or not source.strip() or not version.strip():raise ValueError("请补全影像、来源与版本")
                if mask:
                    if len(ids)!=(2 if kind=="变化监测" else 1):raise ValueError("影像数量与任务不符")
                    if len(ids)==2 and (not meta["dates"][0] or meta["dates"][0]>=meta["dates"][1]):raise ValueError("需要前后两个日期")
                    im=Image.open(io.BytesIO(mask)).convert("L")
                    if not np.isin(np.array(im),[0,255]).all():raise ValueError("需要黑白二值标签")
                    for i in ids:
                        if Image.open(io.BytesIO(engine.image(db,i)["preview"])).size!=im.size:raise ValueError("尺寸不匹配")
                else:
                    if not meta["season"] or (kind=="作物估产" and not crop):raise ValueError("请补全季次与作物")
                    meta["series"]=engine.features(db,meta)
                with db:
                    k=db.execute("INSERT INTO samples(kind,meta,mask) VALUES(?,?,?)",(kind,json.dumps(meta,ensure_ascii=False),mask)).lastrowid
                    db.executemany("INSERT INTO links VALUES(?,?)",[(k,i) for i in ids])
                st.rerun()
            return
        if mode in ("crop-type","yield"):
            kind=types[4 if mode=="crop-type" else 5]
            from practice import practice
            selection=practice(mode,db)
            if selection=="模板案例" and mode=="yield":
                with st.expander("公开田间试验 · AGIcam 春小麦"):
                    raw=st.file_uploader("Spring_wheat_data.csv · Zenodo 17970104",type=["csv"])
                    if raw and st.button("按品种留出评估"):
                        from field_validation import wheat
                        result=wheat(raw.getvalue())
                        with db:
                            db.execute("INSERT INTO runs(kind,params,status,detail) VALUES(?,?,?,?)",("小麦估产验证","AGIcam 2022","完成",json.dumps(result,ensure_ascii=False)))
                        st.json(result)
            if selection=="模板案例":return
            candidates={r["id"]:json.loads(r["meta"]) for r in db.execute("SELECT * FROM samples WHERE kind=?",(kind,))}
            if not candidates:return
            target=st.selectbox("预测样本",list(candidates),format_func=lambda i:f"{i} · 地块 {candidates[i]['plot']}")
            launch(kind,[target])
            return
        from case_view import workspace
        workspace(mode,db,items,describe)
