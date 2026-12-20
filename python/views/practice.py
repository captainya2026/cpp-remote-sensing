import json
import io
from pathlib import Path
import pandas as pd
import streamlit as st
from services.survey_engine import native,batch

def store(db,title,source,body):
    native("archive",[dict(kind=title,source=source,detail=body)])

def barley(db):
    st.subheader("明尼苏达大麦 · 跨年估产")
    path=Path(__file__).resolve().parents[2]/"datasets/barley.json"
    if not path.exists():
        if not st.button("下载公开大麦试验数据"):return
        import requests
        r=requests.get("https://cdn.jsdelivr.net/npm/vega-datasets@2.9.0/data/barley.json",timeout=30)
        r.raise_for_status()
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(r.content)
    st.caption("数据来源：Vega Datasets · barley.json，1931–1932 年六个试验站。")
    rows=native("barley",json.loads(path.read_text(encoding="utf8")))
    data=pd.DataFrame(rows,columns=["地点","品种","预测","实测","预测偏差"])
    site=st.selectbox("试验站",data["地点"].unique())
    sub=data[data["地点"]==site].set_index("品种")[["预测","实测"]]
    st.bar_chart(sub)
    mae=native("errors",sub[["实测","预测"]].values.tolist())["mae"]
    err=data[data["地点"]==site].set_index("品种")["预测偏差"]
    st.metric("本站平均绝对误差",f"{mae:.2f} 蒲式耳/英亩")
    worst=err.abs().idxmax()
    st.write(f"模型直接用上一年同站同品种的单产预测下一年。本站偏差最大的是 {worst}，预测减实测为 {err.loc[worst]:+.2f} 蒲式耳/英亩。该基线未考虑天气和管理差异。")
    st.dataframe(sub.assign(预测偏差=err))
    st.download_button("下载全部试验站对照表",data.to_csv(index=False).encode("utf-8-sig"),"barley.csv")
    if st.button("归档本站估产对照"):
        store(db,"大麦跨年估产",site,{"单位":"bu/acre","年份":1932,"MAE":float(mae),"结果":sub.to_dict()})
        st.success("已归档")
    if st.button("移除本地大麦样例"):
        path.unlink(missing_ok=True)
        st.rerun()

def classification(db):
    st.subheader("Winnipeg · 七类作物辨识")
    row=db.execute("SELECT detail FROM runs WHERE kind=? ORDER BY id DESC LIMIT 1",("公开分类实验",)).fetchone()
    result=json.loads(row[0]) if row else {}
    if st.button("重新计算公开样本" if "matrix" in result else "生成分类图表"):
        from analysis.field_validation import classify
        result=classify()
        store(db,"公开分类实验","UCI 525",result)
    if "matrix" not in result:return
    names=["玉米","豌豆","油菜","大豆","燕麦","小麦","阔叶作物"]
    labels=[names[int(i)-1] for i in result["labels"]]
    matrix=pd.DataFrame(result["matrix"],index=labels,columns=labels)
    summary=native("classification",result["matrix"])
    st.metric("留出样本准确率",f"{summary['accuracy']:.2%}")
    st.bar_chart(pd.DataFrame({"各类召回率 (%)":[100*r["recall"] if r["recall"] is not None else None for r in summary["rows"]]},index=labels))
    # 讲解：行是调查类别，列是模型预测。对角线表示正确分类。
    st.dataframe(matrix)
    key=st.selectbox("检查一类作物",labels)
    row=summary["rows"][labels.index(key)]
    message=f"{key} 有 {row['support']} 个测试样本，其中 {row['errors']} 个误判。"
    if row["confused"] is not None:
        message+=f"最常混淆为 {labels[row['confused']]}，共 {row['mistakes']} 个。"
    st.write(message)
    with st.expander("分类精度与宏平均 F1"):
        st.metric("宏平均 F1",f"{summary['macroF1']:.3f}")
        st.dataframe(pd.DataFrame(summary["rows"],index=labels)[["precision","recall","f1"]].rename(
            columns={"precision":"精确率","recall":"召回率","f1":"F1"}))
    st.download_button("下载混淆矩阵",matrix.to_csv().encode("utf-8-sig"),"confusion.csv")

def read_series(files,polygons,labels,red,nir):
    if len(files)<3 or not polygons or not labels or red==nir:raise ValueError("请补全输入，并指定不同的红光和近红外波段")
    geo=json.loads(polygons.getvalue())
    observations=[dict(name=f.name,values=batch("indices",f.getvalue(),geo=geo,red=red,nir=nir)) for f in files]
    result=native("series",dict(observations=observations,labels=labels.getvalue().decode("utf-8-sig")))
    rows=result["plots"]
    ids=[p["id"] for p in rows]
    return (pd.DataFrame([p["x"] for p in rows],index=ids,columns=pd.to_datetime(result["dates"])),
            pd.DataFrame([(p["label"] or None,p["yield"]) for p in rows],index=ids,columns=["crop","yield_kg_ha"]))

def own(mode,db):
    is_crop=mode=="crop-type"
    st.subheader("我的地块 · 多期影像分析")
    st.caption("上传同一生长季至少 3 期已校正的多波段 GeoTIFF，文件名以 YYYY-MM-DD 开头。边界使用 WGS84 GeoJSON，属性 plot 为唯一地块编号。留空目标地块的标签。")
    files=st.file_uploader("选择多期影像",type=["tif","tiff"],accept_multiple_files=True)
    polygons=st.file_uploader("地块边界",type=["geojson","json"])
    labels=st.file_uploader("地块调查 CSV",type="csv",key="survey_labels")
    st.download_button("下载调查表模板","plot,crop,yield_kg_ha\nA,,\nB,,\n","labels.csv")
    red=st.number_input("红光波段",1,100,3)
    nir=st.number_input("近红外波段",1,100,4)
    joint=mode=="joint"
    if joint:
        st.caption("填写至少两种作物，每类推荐至少 4 个有实测单产的地块。待测地块的 crop 和 yield_kg_ha 均留空。")
        if not st.checkbox("同时计算分类与单产"):return
    elif not st.button("分析上传影像"):return
    x,data=read_series(files,polygons,labels,red,nir)
    if joint:
        from analysis.joint_farm import show
        return show(db,x,data,None,"联合分析 · "+", ".join(f.name for f in files))
    st.line_chart(x.T)
    from services.survey_engine import fit
    if not is_crop and data.crop.nunique()!=1:raise ValueError("估产需填写同一种作物名称")
    rows=fit(x,data,"class" if is_crop else "yield")
    target=x.loc[[r["id"] for r in rows]].copy()
    if is_crop:
        target["预测类别"]=[r["label"] for r in rows]
        target["决策树"]=[r["tree"] for r in rows]
        target["加权 KNN"]=[r.get("weighted","样本不足") for r in rows]
        target["随机森林"]=[r["forest"] for r in rows]
    else:
        target["预测单产_kg_ha"]=[r["yield"] for r in rows]
        target["岭回归对照_kg_ha"]=[r["ridge"] for r in rows]
        if target["预测单产_kg_ha"].isna().any():st.warning("训练地块不足、特征线性相关或预测为负，请复核样本。")
    target.columns=target.columns.map(str)
    st.dataframe(target)
    store(db,"自有影像分类" if is_crop else "自有影像估产",json.dumps([f.name for f in files]),json.loads(target.to_json(orient="index",date_format="iso")))

def practice(mode,db):
    selection=st.radio("数据来源",["模板案例","上传自己的影像"],horizontal=True)
    if selection=="上传自己的影像":own(mode,db)
    elif mode=="crop-type":classification(db)
    else:barley(db)
    return selection
