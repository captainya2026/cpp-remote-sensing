"""Streamlit controls for the C++ analysis engines."""
import io
import numpy as np
import pandas as pd
import requests
import streamlit as st
from PIL import Image, ImageDraw
from rasterio.io import MemoryFile
from survey_engine import API

NAMES=["ExG","NDVI","NDWI","GNDVI","SAVI"]

def execute(endpoint,body,params):
    res=requests.post(API+"/lab/"+endpoint,data=body,params=params,timeout=90)
    if not res.ok:raise ValueError(res.content.decode("utf8","replace")[:150] or f"分析服务返回 HTTP {res.status_code}")
    return res

def spectral(pixels,op):
    packed=np.ascontiguousarray(pixels,dtype="<f4")
    flat=packed.reshape(-1,4)
    out=np.empty(len(flat),np.float32)
    times=np.zeros(4)
    # Stay below the server's 10 MiB request limit, including for large GeoTIFFs.
    for first in range(0,len(flat),524288):
        block=slice(first,first+524288)
        response=execute("spectral",flat[block].tobytes(),{"op":NAMES.index(op)})
        out[block]=np.frombuffer(response.content,dtype="<f4")
        times+=np.fromstring(response.headers["X-Milliseconds"],sep=",")
        if response.headers["X-Identical"]!="1":raise ValueError("线程输出不一致，已停止使用本次结果")
    return out.reshape(packed.shape[:2]),times.tolist()

def ndvi(red,nir):
    # Split large rasters into bounded blocks without changing the pixel grid.
    out=np.empty(red.shape,np.float32)
    step=max(1,2000000//red.shape[1])
    for start in range(0,len(red),step):
        part=slice(start,start+step)
        arr=np.zeros((*red[part].shape,4),np.float32)
        arr[:,:,0]=red[part]
        arr[:,:,3]=nir[part]
        out[part]=spectral(arr,"NDVI")[0]
    return out

def measure(src,pid):
    with MemoryFile(src["original"]) as f,f.open() as ds:
        h,w=ds.shape
        if h*w>4000000 or ds.count<3:
            st.info("性能实验支持至少三个波段、不超过 400 万像素的影像。")
            return
        st.caption("四通道可能包含透明度。仅在确认第 4 波段为近红外时启用多光谱指数。")
        use_nir=ds.count>=4 and st.checkbox("第 4 波段是近红外",value=src["name"].startswith("NAIP "),key=f"nir{pid}")
        op=st.selectbox("光谱指数",NAMES if use_nir else ["ExG"],key=f"index{pid}")
        scale=st.number_input("原始值除数（SAVI 需要 0–1 反射率）",min_value=0.001,
            value=255. if ds.dtypes[0]=="uint8" else 1.,key=f"scale{pid}")
        if not st.checkbox("运行 1 / 2 / 4 / 8 线程实验",key=f"run{pid}"):return
        count=4 if use_nir else 3
        data=ds.read(list(range(1,count+1)),masked=True).astype("float32").filled(np.nan)
        pixels=np.full((h,w,4),np.nan,np.float32)
        pixels[:,:,:count]=data.transpose(1,2,0)/scale
    values,t=spectral(pixels,op)
    valid=np.isfinite(values)
    if not valid.any():
        st.warning("没有可用像元，请检查波段和分母。")
        return
    low,high=np.percentile(values[valid],[2,98])
    intensity=np.clip((np.nan_to_num(values)-low)/max(high-low,1e-6),0,1)
    rgb=np.stack([220-180*intensity,175+36*intensity,98+24*intensity],axis=2).astype("uint8")
    rgb[~valid]=0
    st.image(rgb,caption=f"{op} · 黄褐色低值，绿色高值，黑色为无效区 · 有效像元均值 {values[valid].mean():.4f}")
    data=pd.DataFrame({"线程":[1,2,4,8],"耗时 (ms)":t,"加速比":[t[0]/v if v else np.nan for v in t]})
    st.dataframe(data,hide_index=True)
    st.bar_chart(data.set_index("线程")["加速比"])
    st.caption("各分块运行三次，汇总耗时中位数，包含线程调度，不含读图与网络传输。所有线程结果逐像素一致。航拍亮度计算仅供教学对比。")
    st.download_button("下载实测数据",data.to_csv(index=False).encode("utf-8-sig"),op+".csv")

def road_lab(base,blob,pid):
    w,h=base.size
    if w*h>4000000:
        st.info("路网实验最多支持 400 万像素。")
        return
    st.caption("教学模拟 · 按道路掩膜的八邻域计算，左上角为 (0, 0)。结果不用于实际导航。")
    def point(key,label):
        x,y=st.columns(2)
        return {key+"x":x.number_input(label+"列",0,w-1,key=f"{pid}{key}x"),
                key+"y":y.number_input(label+"行",0,h-1,key=f"{pid}{key}y")}
    params={}
    if st.checkbox("手动设置起点与终点",key=f"manual{pid}"):
        params.update(point("s","起点"))
        params.update(point("e","终点"))
    if st.checkbox("模拟圆形阻断区",key=f"block{pid}"):
        params.update(point("b","阻断中心"))
        params["r"]=st.slider("阻断半径（像素）",1,150,10)
    response=execute("road",blob,params)
    n,total,largest,s,t,normal,cost,a,d,ta,td=map(float,response.headers["X-Network"].split(","))
    code=np.asarray(Image.open(io.BytesIO(response.content)))
    pic=base.convert("RGB")
    pixels=np.array(pic)
    pixels[code==1]=[115,160,182]
    pixels[code==2]=[255,255,255]
    pixels[code==3]=[237,65,79]
    pic=Image.fromarray(pixels)
    draw=ImageDraw.Draw(pic)
    for value,color in [(4,"#ffb643"),(5,"#10ef94")]:
        for y,x in zip(*np.where(code==value)):
            draw.ellipse((int(x)-2,int(y)-2,int(x)+2,int(y)+2),fill=color)
    for i,color in [(int(s),"#2158ff"),(int(t),"#ff48ae")]:
        x,y=i%w,i//w
        draw.ellipse((x-7,y-7,x+7,y+7),fill=color,outline="white",width=2)
    st.image(pic,caption="蓝点起点 · 粉点终点 · 白色骨架 · 红色阻断 · 橙色原路径 · 绿色当前路径")
    st.write(f"原路网 {int(n)} 个连通域，最大连通域占 {largest/total:.1%}。起点 {divmod(int(s),w)[::-1]}，终点 {divmod(int(t),w)[::-1]}。")
    if normal<0:st.warning("原路网不连通，或起终点没有落在道路上。")
    elif cost<0:st.warning(f"原路径 {normal:.1f} 像素，阻断后不可达。")
    else:st.write(f"最短距离 {cost:.1f} 像素 · 绕行增量 {cost-normal:.1f} 像素")
    st.dataframe(pd.DataFrame({"搜索方法":["A*","Dijkstra"],"访问节点":[int(a),int(d)],"耗时 (ms)":[ta,td]}),hide_index=True)
    buf=io.BytesIO()
    pic.save(buf,"PNG")
    st.download_button("下载路网模拟图",buf.getvalue(),"route.png")


def grade(values,cuts):
    import json
    data=np.ascontiguousarray(values,dtype="<f4").ravel()
    classes=np.zeros(data.size,np.uint8)
    counts=np.zeros(4,np.int64)
    for offset in range(0,len(data),2000000):
        block=slice(offset,offset+2000000)
        response=requests.post(API+"/native/grade",params={"cuts":json.dumps(cuts.tolist())},
                               data=data[block].tobytes(),timeout=60)
        response.raise_for_status()
        classes[block]=np.frombuffer(response.content,dtype=np.uint8)
        counts+=np.asarray(json.loads(response.headers["X-Counts"]))
    classes[classes==255]=0  # Display invalid pixels in the separate NoData layer.
    return classes.reshape(values.shape),counts
