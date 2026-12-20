"""Reproducible evaluation on the public UCI Winnipeg crop dataset."""
from pathlib import Path
from zipfile import ZipFile
import numpy as np
import pandas as pd
import requests

def classify():
    path=Path(__file__).resolve().parents[2]/"datasets"/"uci.zip"
    if not path.exists():
        url="https://archive.ics.uci.edu/static/public/525/crop+mapping+using+fused+optical+radar+data+set.zip"
        response=requests.get(url,timeout=180)
        response.raise_for_status()
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(response.content)
    columns=["label"]+[f"f{i}" for i in range(99,175)]
    with ZipFile(path) as archive, archive.open("WinnipegDataset.txt") as raw:
        data=pd.read_csv(raw,usecols=columns).dropna()
    test=data.groupby("label").sample(frac=.2,random_state=42)
    from services.survey_engine import batch
    data.loc[test.index,"label"]*=-1
    result=batch("winnipeg",data[columns].to_numpy(dtype="<f8"))
    result["source"]="https://archive.ics.uci.edu/dataset/525/"
    return result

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
    from services.survey_engine import native
    result=native("ols",[[r.avg,r.peak,r.y,bool(test.loc[i])] for i,r in plots.iterrows()])
    return {"source":"https://zenodo.org/records/17970104","model":"AGIcam C++ OLS v2","VI":str(vi),
            "train":int((~test).sum()),"test":result["count"],"MAE kg/ha":result["mae"],"RMSE kg/ha":result["rmse"]}
