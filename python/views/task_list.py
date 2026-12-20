import streamlit as st
import services.survey_engine as engine

def jobs(db,items,types):
    a,b,c,d=st.columns([3,2,2,1],vertical_alignment="bottom")
    q=a.text_input("查找记录",placeholder="编号、影像名或地块").strip().casefold()
    kind=b.selectbox("任务类别",["全部案例"]+types)
    status=c.selectbox("处理状态",["全部状态","排队","运行中","完成","失败"])
    d.button("刷新")
    matched=engine.native("jobs",dict(query=q,kind="" if kind=="全部案例" else kind,
                                      status="" if status=="全部状态" else status))
    with st.expander("运行性能"):
        stats=engine.native("performance",{})
        st.write(f"任务排队 {stats['queued']} · 运行中 {stats['running']} · 工作线程 {stats['active']}/{stats['workers']} · 线程池待执行 {stats['pending']}")
        if stats["rows"]:
            st.dataframe([{"处理类型":row["kind"],"执行次数":row["count"],"失败":row["failed"],
                "平均耗时 (ms)":round(row["meanMs"],2),"近期 P95 (ms)":round(row["p95Ms"],2)}
                for row in stats["rows"]],hide_index=True)
            st.caption("累计值自服务启动起计算。P95 取各类型最近 100 次以内的执行耗时，不含排队。")
        else:st.write("服务启动后尚无执行记录。")
    # 讲解：记录数按当前筛选条件统计，选中一行后可管理编号或删除结果。
    if not matched:
        st.info("没有符合条件的记录。")
        return
    import hashlib
    key=hashlib.sha256(repr(matched).encode()).hexdigest()
    controls=st.container()
    selection=st.dataframe([dict(zip(["编号","案例","输入","状态"],r[2:])) for r in matched],
        hide_index=True,width="stretch",height=min(326,38+35*len(matched)),key=key,
        on_select="rerun",selection_mode="single-row",column_config={"输入":st.column_config.TextColumn(width="large")})
    if not selection.selection.rows:return
    group,i,code,kind,source,state=matched[selection.selection.rows[0]]
    uid=f"{group}{i}"
    building=group=="B"
    url=engine.API+"/tasks/"+str(i)
    with controls.container(border=True):
        st.write(f"{kind} · {code}　{state}　"+(("结果 "+(str(i) if building else uid)) if state=="完成" else ""))
        st.caption(source)
        if state=="完成":
            if kind in ("作物分类","作物估产"):
                result=engine.requests.get(engine.API.removesuffix("/api")+"/desk/farm-report/"+uid,timeout=15)
                if result.ok:st.download_button("下载农业分析报告",result.content,uid+".html","text/html")
                else:st.warning("此记录暂时无法生成报告。")
            else:
                from views.case_view import report_links
                report_links(uid,True)
        if state=="失败":
            sql="SELECT error FROM tasks WHERE id=?" if building else "SELECT detail FROM runs WHERE id=?"
            msg=db.execute(sql,(i,)).fetchone()
            if msg:st.error(msg[0])
        left,mid,right=st.columns([3,1.5,1.5],vertical_alignment="bottom")
        new=left.text_input("自定义编号",code,max_chars=48,key=uid+key).strip()
        if mid.button("保存编号",disabled=new==code):
            if not new or (not building and new.upper().startswith("S") and new[1:].isdigit()):
                st.error("请填写编号，S 加数字为系统保留。")
            elif building:
                r=engine.requests.patch(url+"/code",files={"code":(None,new)},timeout=10)
                if r.ok:st.rerun()
                st.error("编号重复或不符合格式要求。")
            else:
                try:
                    engine.native("rename",dict(id=i,code=new))
                    st.rerun()
                except ValueError as exc:st.error(str(exc))
        if state in ("完成","失败"):
            with right.popover("删除记录"):
                st.write("将同时删除这条任务的结果，原始影像保留。")
                if st.button("确认删除 "+code,key="delete"+uid):
                    if building:engine.requests.delete(url,timeout=10).raise_for_status()
                    else:
                        engine.native("delete",dict(id=i))
                    st.rerun()
