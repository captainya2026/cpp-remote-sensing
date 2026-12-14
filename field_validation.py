"""Reproducible evaluation on the public UCI Winnipeg crop dataset."""
from pathlib import Path
from zipfile import ZipFile
import numpy as np
import pandas as pd
import requests

def classify():
    path=Path(__file__).parent/"build"/"uci.zip"
    if not path.exists():
        url="https://archive.ics.uci.edu/static/public/525/crop+mapping+using+fused+optical+radar+data+set.zip"
        response=requests.get(url,timeout=180)
        response.raise_for_status()
        path.write_bytes(response.content)
    columns=["label"]+[f"f{i}" for i in range(99,175)]
    with ZipFile(path) as archive, archive.open("WinnipegDataset.txt") as raw:
        data=pd.read_csv(raw,usecols=columns).dropna()
    test=data.groupby("label").sample(frac=.2,random_state=42)
    train=data.drop(test.index)
    features=columns[1:]
    scale=train[features].std().replace(0,1)
    centers=train.groupby("label")[features].mean()
    distances=np.column_stack([(((test[features]-row)/scale)**2).sum(axis=1) for _,row in centers.iterrows()])
    predicted=centers.index.to_numpy()[distances.argmin(axis=1)]
    matrix=pd.crosstab(test.label.to_numpy(),predicted)
    return {"matrix":matrix.to_numpy().tolist(),"labels":matrix.index.tolist(),"source":"https://archive.ics.uci.edu/dataset/525/","classes":len(centers),"train":len(train),"test":len(test),"accuracy":float(np.mean(predicted==test.label.to_numpy()))}

def wheat(raw):
    import hashlib
    from io import BytesIO
    if hashlib.md5(raw).hexdigest()!="268d9b633b40e41ac3d1847e14fcd802":
        raise ValueError("请选择 AGIcam 原始 Spring_wheat_data.csv 文件")
    data=pd.read_csv(BytesIO(raw))
    data.columns=data.columns.str.strip().str.lower()
    data=data.dropna(subset=["vi","mean","yield_kg/ha","variety","rep_var"])
    vi=data["vi"].value_counts().index[0]
    data=data[data.vi==vi]
    plots=data.groupby(["variety","rep_var"]).agg(avg=("mean","mean"),peak=("mean","max"),y=("yield_kg/ha","median")).reset_index()
    varieties=plots.variety.unique()
    if len(varieties)<5:
        raise ValueError("独立品种数不足，无法留出测试")
    test=plots.variety.isin(np.random.default_rng(42).permutation(varieties)[::5])
    x=np.column_stack([np.ones(len(plots)),plots.avg,plots.peak])
    coef,_,rank,_=np.linalg.lstsq(x[~test],plots.y[~test],rcond=None)
    if rank<3:raise ValueError("特征矩阵秩不足")
    error=x[test]@coef-plots.y[test].to_numpy()
    return {"source":"https://zenodo.org/records/17970104","model":"AGIcam OLS v1","VI":str(vi),"train":int((~test).sum()),"test":int(test.sum()),"MAE kg/ha":float(np.abs(error).mean()),"RMSE kg/ha":float(np.sqrt(np.mean(error**2)))}
