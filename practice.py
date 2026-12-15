import json
import io
from pathlib import Path
import numpy as np
import pandas as pd
import streamlit as st
from rasterio.io import MemoryFile
from rasterio.warp import transform_geom
from rasterio.features import geometry_mask

def store(db,title,source,body):
    with db:
        db.execute("INSERT INTO runs(kind,params,status,detail) VALUES(?,?,?,?)",
                   (title,source,"完成",json.dumps(body,ensure_ascii=False)))

def barley(db):
    st.subheader("明尼苏达大麦 · 跨年估产")
    st.caption("Vega barley 田间试验，单位为蒲式耳/英亩。用 1931 年同地点同品种单产预测 1932 年，作为历史基线。")
    path=Path(__file__).parent/"build/barley.json"
    if not path.exists():
        if not st.button("下载公开大麦试验数据"):return
        import requests
        r=requests.get("https://cdn.jsdelivr.net/npm/vega-datasets@2.9.0/data/barley.json",timeout=30)
        r.raise_for_status()
        path.write_bytes(r.content)
    st.caption("数据来源：Vega Datasets · barley.json，1931–1932 年六个试验站。")
    data=pd.read_json(path).pivot(index=["site","variety"],columns="year",values="yield").dropna().reset_index()
    data.columns=["地点","品种","预测","实测"]
    site=st.selectbox("试验站",data["地点"].unique())
    sub=data[data["地点"]==site].set_index("品种")[["预测","实测"]]
    st.bar_chart(sub)
    err=sub["预测"]-sub["实测"]
    st.metric("本站平均绝对误差",f"{err.abs().mean():.2f} 蒲式耳/英亩")
    worst=err.abs().idxmax()
    st.write(f"模型直接用上一年同站同品种的单产预测下一年。本站偏差最大的是 {worst}，预测减实测为 {err.loc[worst]:+.2f} 蒲式耳/英亩。该基线未考虑天气和管理差异。")
    st.dataframe(sub.assign(预测偏差=err))
    st.download_button("下载全部试验站对照表",data.to_csv(index=False).encode("utf-8-sig"),"barley.csv")
    if st.button("归档本站估产对照"):
        store(db,"大麦跨年估产",site,{"单位":"bu/acre","年份":1932,"MAE":float(err.abs().mean()),"结果":sub.to_dict()})
        st.success("已归档")
    if st.button("移除本地大麦样例"):
        path.unlink(missing_ok=True)
        st.rerun()

def classification(db):
    st.subheader("Winnipeg · 七类作物辨识")
    st.caption("UCI 525 的两期光学特征。按类别随机留出 20%，无法识别同一地块内的相关样本。")
    row=db.execute("SELECT detail FROM runs WHERE kind=? ORDER BY id DESC LIMIT 1",("公开分类实验",)).fetchone()
    result=json.loads(row[0]) if row else {}
    if st.button("重新计算公开样本" if "matrix" in result else "生成分类图表"):
        from field_validation import classify
        result=classify()
        store(db,"公开分类实验","UCI 525",result)
    if "matrix" not in result:return
    names=["玉米","豌豆","油菜","大豆","燕麦","小麦","阔叶作物"]
    labels=[names[int(i)-1] for i in result["labels"]]
    st.caption("UCI 525 · "+ "、".join(labels)+"。第七类 Broadleaf 未细分到具体品种。")
    matrix=pd.DataFrame(result["matrix"],index=labels,columns=labels)
    st.metric("留出样本准确率",f"{result['accuracy']:.2%}")
    st.bar_chart(pd.DataFrame({"各类召回率 (%)":100*np.diag(matrix)/matrix.sum(axis=1)}))
    st.caption("最近质心分类按两期光学特征与各类中心的距离判别。召回率 = 正确识别数 ÷ 该类调查总数。")
    st.caption("行是调查类别，列是模型预测。对角线表示正确分类。")
    st.dataframe(matrix)
    key=st.selectbox("检查一类作物",labels)
    errors=matrix.loc[key].drop(key)
    st.write(f"{key} 有 {matrix.loc[key].sum()} 个测试样本，其中 {errors.sum()} 个误判。最常混淆为 {errors.idxmax()}，共 {errors.max()} 个。")
    st.download_button("下载混淆矩阵",matrix.to_csv().encode("utf-8-sig"),"confusion.csv")

def read_series(files,polygons,labels,red,nir,cpp=False):
    if len(files)<3 or not polygons or not labels or red==nir:raise ValueError("请补全输入，并指定不同的红光和近红外波段")
    data=pd.read_csv(labels,dtype={"plot":str}).set_index("plot",verify_integrity=True)
    geo=json.loads(polygons.getvalue())["features"]
    plots={str(f["properties"]["plot"]):f["geometry"] for f in geo}
    if len(plots)!=len(geo) or set(plots)!=set(data.index):raise ValueError("地块编号重复或与调查表不一致")
    series={}
    for file in sorted(files,key=lambda f:f.name):
        day=pd.to_datetime(file.name[:10],format="%Y-%m-%d").date()
        if day in series:raise ValueError("重复观测日期")
        with MemoryFile(file.getvalue()) as mem,mem.open() as ds:
            if not ds.crs or ds.width*ds.height>16000000:raise ValueError("影像需要坐标系且不超过 1600 万像素")
            a,b=ds.read([red,nir],masked=True).astype("float32").filled(np.nan)
            if cpp:
                from analysis_lab import ndvi
                index=ndvi(a,b)
            else:
                index=np.divide(b-a,b+a,out=np.full_like(a,np.nan),where=(a+b)>0)
            series[day]={}
            for key,g in plots.items():
                mask=geometry_mask([transform_geom("EPSG:4326",ds.crs,g)],ds.shape,ds.transform,invert=True)
                valid=mask & np.isfinite(index)
                if not valid.any():raise ValueError(f"{day} 地块 {key} 缺少观测，请检查影像范围及无效值")
                series[day][key]=float(np.median(index[valid]))
    x=pd.DataFrame(series).loc[data.index]
    return x,data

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
    x,data=read_series(files,polygons,labels,red,nir,cpp=joint)
    if joint:
        from joint_farm import show
        return show(db,x,data,None,"联合分析 · "+", ".join(f.name for f in files))
    st.line_chart(x.T)
    if is_crop:
        centers=x.groupby(data["crop"]).mean()
        if len(centers)<2:raise ValueError("至少需要两种有实地标签的作物")
        target=x[data.crop.isna()]
        if target.empty:raise ValueError("请留空待预测地块的 crop")
        distances=np.stack([np.linalg.norm(target-row,axis=1) for _,row in centers.iterrows()])
        target=target.assign(预测类别=centers.index.to_numpy()[distances.argmin(axis=0)])
    else:
        if data.crop.nunique()!=1 or data.crop.isna().any():raise ValueError("估产需填写同一种作物名称")
        y=pd.to_numeric(data.yield_kg_ha)
        valid=y.notna()
        design=np.column_stack([np.ones(len(x)),x.mean(axis=1),x.max(axis=1)])
        if valid.sum()<4 or valid.all() or np.linalg.matrix_rank(design[valid])<3:raise ValueError("需至少 4 个有差异的实测地块及待预测地块")
        coef=np.linalg.lstsq(design[valid],y[valid],rcond=None)[0]
        target=x[~valid].assign(预测单产_kg_ha=design[~valid]@coef)
    target.columns=target.columns.map(str)
    st.dataframe(target)
    store(db,"自有影像分类" if is_crop else "自有影像估产",json.dumps([f.name for f in files]),json.loads(target.to_json(orient="index",date_format="iso")))

def practice(mode,db):
    selection=st.radio("数据来源",["模板案例","上传自己的影像"],horizontal=True)
    if selection=="上传自己的影像":own(mode,db)
    elif mode=="crop-type":classification(db)
    else:barley(db)
    return selection
