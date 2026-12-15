import json
import sqlite3
import streamlit as st
import survey_engine as engine

def jobs(db,items,types):
    aliases={"公开分类实验":"作物分类","自有影像分类":"作物分类","自有影像估产":"作物估产",
             "大麦跨年估产":"作物估产","小麦估产验证":"作物估产"}
    rows=[]
    for r in db.execute("SELECT id,kind,params,status,code FROM runs ORDER BY id DESC"):
        kind=aliases.get(r["kind"],r["kind"])
        if kind not in types:continue
        try:args=json.loads(r["params"])
        except ValueError:args=r["params"]
        if isinstance(args,list):
            args=" → ".join(items.get(i,{}).get("name",str(i)) if isinstance(i,int) and kind in types[:4] else str(i) for i in args)
        if kind in types[4:] and r["kind"]==kind and str(args).isdigit():args="样本 "+str(args)
        rows.append(("S",r["id"],r["code"] or "S"+str(r["id"]),kind,str(args),r["status"]))
    if db.execute("SELECT 1 FROM sqlite_master WHERE name='building_cases'").fetchone():
        names={"queued":"排队","running":"运行中","completed":"完成","failed":"失败"}
        for t in db.execute("""SELECT t.id,t.code,i.name,t.state FROM tasks t JOIN building_cases b ON b.task=t.id
                            JOIN images i ON i.id=t.image_id WHERE t.requested_threshold='buildings' ORDER BY t.id DESC"""):
            rows.append(("B",t[0],t[1] or str(t[0]),types[0],t[2],names.get(t[3],t[3])))
    a,b,c,d=st.columns([3,2,2,1],vertical_alignment="bottom")
    q=a.text_input("查找记录",placeholder="编号、影像名或地块").strip().casefold()
    kind=b.selectbox("任务类别",["全部案例"]+types)
    status=c.selectbox("处理状态",["全部状态","排队","运行中","完成","失败"])
    d.button("刷新")
    matched=[r for r in rows if (kind=="全部案例" or r[3]==kind) and (status=="全部状态" or r[5]==status)
             and q in (str(r[2])+" "+r[4]).casefold()]
    st.caption(f"显示 {len(matched)} / {len(rows)} 条记录　·　选择一行管理编号或删除结果")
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
                    with db:db.execute("UPDATE runs SET code=? WHERE id=?",(new,i))
                    st.rerun()
                except sqlite3.IntegrityError:st.error("编号已使用。")
        if state in ("完成","失败"):
            with right.popover("删除记录"):
                st.write("将同时删除这条任务的结果，原始影像保留。")
                if st.button("确认删除 "+code,key="delete"+uid):
                    if building:engine.requests.delete(url,timeout=10).raise_for_status()
                    else:
                        with db:db.execute("DELETE FROM runs WHERE id=? AND status IN ('完成','失败')",(i,))
                    st.rerun()
