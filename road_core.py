import streamlit as st, numpy as np, io
from PIL import Image
from survey_engine import ROOT
@st.cache_resource
def road_model():
    import onnxruntime as ort
    opts=ort.SessionOptions()
    opts.intra_op_num_threads=4
    return ort.InferenceSession(str(ROOT/"models/deepness-roads.onnx"),opts,providers=["CPUExecutionProvider"])

@st.cache_data(max_entries=3,show_spinner="正在计算道路范围…")
def extract_roads(preview):
    img=np.asarray(Image.open(io.BytesIO(preview)).convert("RGB"))
    h,w=img.shape[:2]
    padded=np.pad(img,((32,512),(32,512),(0,0)),mode="edge")
    mask=np.zeros((h,w),dtype=bool)
    net=road_model()
    for y in range(0,h,448):
        for x in range(0,w,448):
            tile=padded[y:y+512,x:x+512].transpose(2,0,1)[None].astype("float32")/255
            scores=net.run(None,{net.get_inputs()[0].name:tile})[0][0]
            hh=min(h-y,448);ww=min(w-x,448)
            labels=scores[1]>scores[0]
            mask[y:y+hh,x:x+ww]=labels[32:32+hh,32:32+ww]
    return mask

