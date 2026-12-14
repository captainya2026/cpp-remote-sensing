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
        def launch(kind,args):
            if st.button("提交"+kind):
                st.success(f"专题任务 S{engine.enqueue(db,kind,args)} 已登记")
        if mode=="downloads":
            st.caption("美国 NAIP 公共领域正射影像 · RGB 与近红外 · Microsoft Planetary Computer")
            area=st.selectbox("教学样区",list(engine.AREAS))
            st.write("西、南、东、北边界",engine.AREAS[area])
            date=st.selectbox("采集日期",list(engine.PRODUCTS))
            st.code(engine.PRODUCTS[date])
            launch("下载",[area,date])
            return
        if mode in ["jobs","layers"]:
            if mode=="jobs":st.button("刷新进度")
            records=[dict(r) for r in db.execute("SELECT id,kind,params,status,detail,code FROM runs ORDER BY id DESC")]
            if mode=="jobs":
                for t in engine.requests.get(engine.API+"/tasks",timeout=10).json():
                    code=t.get("code") or str(t["task_id"])
                    state={"running":"运行中","queued":"排队","completed":"完成","failed":"失败"}[t["state"]]
                    with st.expander(f"{code} · {t['name']} · {state}"):
                        st.write("类型", "建筑提取" if t["requested_threshold"]=="buildings" else "阈值处理","输入影像",t["image_id"])
                        if t.get("result_url"):st.write("结果编号",t["task_id"])
                        if t["error"]:st.error(t["error"])
                        url=engine.API+"/tasks/"+str(t["task_id"])
                        new=st.text_input("编号",value=code,key=url)
                        if st.button("保存编号",key=url+"edit"):
                            resp=engine.requests.patch(url+"/code",files={"code":(None,new.strip())},timeout=10)
                            resp.raise_for_status()
                            st.rerun()
                        if state!="运行中" and st.checkbox("确认删除记录及结果",key=url+"confirm"):
                            if st.button("删除",key=url+"del"):
                                engine.requests.delete(url,timeout=10).raise_for_status()
                                st.rerun()
            for r in records:
                if mode=="layers" and r["status"]!="完成":continue
                number=r["code"] or f"S{r['id']}"
                with st.expander(f"{number} · {r['kind']} · {r['status']}"):
                    st.write("输入",r["params"])
                    if mode=="jobs":
                        new=st.text_input("专题编号",value=number,key=f"code{r['id']}").strip()
                        if st.button("保存专题编号",key=f"edit{r['id']}"):
                            if not new or len(new)>48 or (new.upper().startswith("S") and new[1:].isdigit()):
                                raise ValueError("自定义编号限 48 字，S 加数字保留给系统。")
                            with db:
                                db.execute("UPDATE runs SET code=? WHERE id=?",(new,r["id"]))
                            st.rerun()
                        if r["status"]=="失败":st.write(r["detail"])
                        if r["status"]=="完成":st.write("结果编号",f"S{r['id']}")
                        if r["status"] in ["完成","失败"] and st.checkbox("确认移除任务及其结果",key=f"ack{r['id']}"):
                            if st.button("删除",key=f"del{r['id']}"):
                                with db:db.execute("DELETE FROM runs WHERE id=?",(r["id"],))
                                st.rerun()
                    else:
                        st.json(json.loads(r["detail"]))
                        result=db.execute("SELECT result FROM runs WHERE id=?",(r["id"],)).fetchone()
                        r["result"]=result[0] if result else None
                        if r["result"]:
                            st.image(r["result"])
                            st.download_button("导出 PNG",r["result"],f"S{r['id']}.png")
            return
        if mode=="samples":
            kind=st.selectbox("案例",types)
            for r in db.execute("SELECT * FROM samples WHERE kind=?",(kind,)):
                with st.expander(f"样本 {r['id']}"):
                    st.json(json.loads(r["meta"]))
                    if r["mask"]:st.image(r["mask"])
                    if st.button("移除样本",key=r["id"]):
                        with db:db.execute("DELETE FROM samples WHERE id=?",(r["id"],))
                        st.rerun()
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
            if mode=="crop-type":
                with st.expander("公开数据验证 · UCI Winnipeg"):
                    st.caption("2012 年两期光学特征，按类别分层随机留出 20% 样本。原表缺少地块编号，无法验证跨地块泛化。")
                    if st.button("运行公开数据分类实验"):
                        from field_validation import classify
                        result=classify()
                        with db:
                            db.execute("INSERT INTO runs(kind,params,status,detail) VALUES(?,?,?,?)",("公开分类实验","UCI 525","完成",json.dumps(result,ensure_ascii=False)))
                        st.json(result)
            if mode=="yield":
                with st.expander("公开田间试验 · AGIcam 春小麦"):
                    raw=st.file_uploader("Spring_wheat_data.csv · Zenodo 17970104",type=["csv"])
                    if raw and st.button("按品种留出评估"):
                        from field_validation import wheat
                        result=wheat(raw.getvalue())
                        with db:
                            db.execute("INSERT INTO runs(kind,params,status,detail) VALUES(?,?,?,?)",("小麦估产验证","AGIcam 2022","完成",json.dumps(result,ensure_ascii=False)))
                        st.json(result)
            candidates={r["id"]:json.loads(r["meta"]) for r in db.execute("SELECT * FROM samples WHERE kind=?",(kind,))}
            if not candidates:st.info("需要同季地块时序和调查样本。每块田至少三个有效日期。");return
            target=st.selectbox("预测样本",list(candidates),format_func=lambda i:f"{i} · 地块 {candidates[i]['plot']}")
            launch(kind,[target])
            return
        if not items:st.info("暂无影像");return
        if mode=="cropland":
            st.write("教学口径为农业用地和翻耕地。排除葡萄园。休耕地只在模型判为上述两类时计入，无法单独识别休耕状态。")
            launch("耕地提取",[st.selectbox("航拍影像",list(items),format_func=describe)])
        if mode=="changes":
            st.caption("比较两期有空间参考的原始影像，仅统计共同有效区域。")
            launch("变化监测",[st.selectbox(k,list(items),format_func=describe) for k in ["前期","后期"]])
