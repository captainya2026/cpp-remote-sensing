import numpy as np
import streamlit as st
from PIL import ImageDraw
from scipy import ndimage

def explain(kind,mask,picture,details=None):
    if kind=="变化监测":
        added,removed,common=[details.get(k,0) for k in ("橙色新增","蓝色减少","绿色共有")]
        net=added-removed
        before=removed+common
        rate=f"{net/before:+.1%}" if before else "前期为零，无法计算比例"
        st.write(f"共同有效区内，建筑候选净变化为 {added:,} − {removed:,} = {net:+,} 像素，相对前期变化率为 {rate}。")
        st.caption("橙色与蓝色若沿同一屋顶成对出现，优先检查影像配准和阴影。净变化不能代表全部发生变化的面积。")
        return
    a=np.asarray(mask.convert("L"))>0
    total=int(a.sum())
    if not total:
        st.caption("未检出前景。请先核对影像尺度和拍摄季节，不能据此认定地物不存在。")
        return
    labels,n=ndimage.label(a,np.ones((3,3)))
    sizes=np.bincount(labels.ravel())[1:]
    largest=int(sizes.max())
    st.write(f"候选覆盖率 {total:,} ÷ {a.size:,} = {total/a.size:.3%}。按八邻域得到 {n:,} 个连通斑块，最大斑块占候选区域的 {largest/total:.1%}。")
    st.caption({"建筑物提取":"相邻屋顶可能合并为同一斑块。对照屋顶边缘检查漏检，斑块数不能直接当作楼栋数。",
        "耕地提取":"检查大片候选是否跨越道路或林带。斑块是模型划出的连续区域，不能代替地籍边界。",
        "道路提取":"此处角点接触即算相连，通断模拟还会排除穿越障碍角点的路径，因此两处连通域数量可能不同。遮挡也可能造成假断点。"
        }.get(kind,"覆盖率只统计预测前景。"))
    if st.checkbox("定位最大的三个候选斑块",key="inspect-"+kind):
        canvas=picture.convert("RGB").copy()
        draw=ImageDraw.Draw(canvas)
        regions=ndimage.find_objects(labels)
        rows=[]
        for rank,index in enumerate(np.argsort(-sizes)[:3],1):
            y,x=regions[index]
            draw.rectangle((x.start,y.start,x.stop-1,y.stop-1),outline="#ffbc22",width=3)
            draw.text((x.start,y.start),str(rank),fill="white",stroke_width=2,stroke_fill="black",font_size=20)
            rows.append({"标记":rank,"候选像素":int(sizes[index]),"左上角 (列, 行)":f"{x.start}, {y.start}"})
        st.image(canvas,caption="黄色框为斑块外接矩形，面积按框内对应斑块的实际像素计算。")
        st.dataframe(rows,hide_index=True)
