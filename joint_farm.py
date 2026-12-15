"""Joint classification and yield estimates from one set of plot observations."""
from pathlib import Path
import hashlib
import io
import json
import requests
import numpy as np
import pandas as pd
import streamlit as st

FILES={"Spring":"268d9b633b40e41ac3d1847e14fcd802","Winter":"ea1ccb9fe9042c45e6791520246e04d4"}

def example():
    rows=[]
    for kind,digest in FILES.items():
        path=Path(__file__).parent/"build"/(kind+"_wheat_data.csv")
        raw=path.read_bytes() if path.exists() else None
        if raw is None or hashlib.md5(raw).hexdigest()!=digest:
            r=requests.get("https://zenodo.org/records/17970104/files/"+path.name+"?download=1",timeout=35)
            r.raise_for_status()
            raw=r.content
            if hashlib.md5(raw).hexdigest()!=digest:raise ValueError("试验数据校验失败")
            path.parent.mkdir(exist_ok=True)
            path.write_bytes(raw)
        d=pd.read_csv(io.BytesIO(raw))
        d=d[d.vi=="NDVI"].copy()
        d.date=pd.to_datetime(d.date,format="%m/%d/%y")
        d=d[d.date.between("2022-06-05","2022-07-30")]
        d["week"]=(d.date-pd.Timestamp("2022-06-05")).dt.days//7
        d["crop"]="春小麦" if kind=="Spring" else "冬小麦"
        d["group"]=kind+d.variety.astype(str)
        rows.append(d)
    d=pd.concat(rows)
    keys=["group","rep_var"]
    x=d.pivot_table(index=keys,columns="week",values="mean",aggfunc="median")
    x=x.dropna(thresh=6).interpolate(axis=1,limit_direction="both")
    x.columns=pd.date_range("2022-06-05",periods=8,freq="7D").strftime("%m-%d")
    truth=d.groupby(keys).agg(crop=("crop","first"),yield_kg_ha=("yield_kg/ha","median")).loc[x.index]
    held=[]
    for _,g in truth.groupby("crop"):
        held.extend(sorted(g.index.get_level_values(0).unique())[::4])
    test=truth.index.get_level_values(0).isin(held)
    x.index=truth.index=[f"田块 {i:02}" for i in range(1,len(x)+1)]
    data=truth.copy()
    data.loc[test,:]=np.nan
    return x,data,truth

def analyze(x,data):
    if not {"crop","yield_kg_ha"}<=set(data.columns):raise ValueError("调查表缺少 crop 或 yield_kg_ha")
    crop=data.crop.astype("string").str.strip().replace("",pd.NA)
    centers=x.groupby(crop).mean()
    target=x[crop.isna()]
    if len(centers)<2 or target.empty:raise ValueError("至少提供两类已知作物，待预测地块留空作物和单产")
    dist=np.linalg.norm(target.to_numpy()[:,None,:]-centers.to_numpy()[None,:,:],axis=2)
    pred=pd.Series(centers.index.to_numpy()[dist.argmin(axis=1)],index=target.index)
    y=pd.to_numeric(data.yield_kg_ha,errors="raise")
    features=pd.DataFrame({"bias":1.,"avg":x.mean(axis=1),"peak":x.max(axis=1)})
    result=pd.Series(np.nan,index=target.index)
    for label in pred.unique():
        train=crop.eq(label).fillna(False)&y.notna()&(y>=0)
        if train.sum()<4 or np.linalg.matrix_rank(features[train])<3:continue
        coef=np.linalg.lstsq(features[train],y[train].astype(float),rcond=None)[0]
        ids=pred.index[pred==label]
        result.loc[ids]=features.loc[ids].to_numpy()@coef
    return pred,result.where(result>=0)

def show(db,x,data,truth,source):
    pred,y=analyze(x,data)
    category=pred.to_frame("预测作物")
    output=pd.DataFrame({"预测作物":pred,"预测单产 (kg/ha)":y.round(1)})
    if truth is not None:
        ref=truth.loc[pred.index]
        category["调查类别"]=ref.crop
        output["实测单产 (kg/ha)"]=ref.yield_kg_ha.round(1)
    st.caption(f"共 {len(x)} 个地块，以下两项分析使用相同的 {len(pred)} 个待测地块。")
    st.line_chart(x.loc[pred.index].T)
    st.subheader("作物分类")
    st.caption("比较每块田的 NDVI 曲线与各类训练样本的平均曲线。")
    if truth is not None:st.metric("留出地块准确率",f"{(pred==ref.crop).mean():.1%}")
    st.dataframe(category)
    st.download_button("下载分类结果",category.to_csv().encode("utf-8-sig"),"classes.csv")
    st.divider()
    st.subheader("作物估产")
    st.caption("按预测作物分别拟合 NDVI 均值、峰值与实测单产的线性回归。")
    if y.isna().any():st.warning("空值表示该类有效实测地块不足 4 个、特征不足或预测为负。")
    if truth is not None and y.notna().any():
        st.metric("平均绝对误差",f"{(y-ref.yield_kg_ha).abs().mean():.1f} kg/ha")
    st.bar_chart(output.select_dtypes("number"),stack=False)
    st.dataframe(output)
    st.download_button("下载单产结果",output.to_csv().encode("utf-8-sig"),"yield.csv")
    if st.button("分别归档两项成果"):
        with db:
            for kind,table in [("作物分类",category),("作物估产",output)]:
                db.execute("INSERT INTO runs(kind,params,status,detail) VALUES(?,?,?,?)",
                           (kind,json.dumps([source],ensure_ascii=False),"完成",table.to_json(orient="index",force_ascii=False)))
        st.success("已保存两条案例记录")

def joint(db):
    st.link_button("C++ 分类与估产模型对比报告","http://127.0.0.1:8080/survey/farm")
    mode=st.radio("共用数据",["模板案例","上传自己的影像"],horizontal=True)
    if mode=="模板案例":
        st.caption("春小麦与冬小麦 · [AGIcam 2022](https://zenodo.org/records/17970104) · CC BY 4.0。使用田间传感器数据，按品种留出测试。6 月 5 日起每周取中位数，保留至少六周的地块并插值补齐。")
        show(db,*example(),"AGIcam 2022 · NDVI 联合实验")
    else:
        from practice import own
        own("joint",db)
