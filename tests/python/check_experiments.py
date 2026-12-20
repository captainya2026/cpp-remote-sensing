"""Integration checks against the running C++ server, without catalog changes."""
import sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/"python"))
import io
import numpy as np
from PIL import Image
import requests
from analysis.analysis_lab import NAMES, spectral, ndvi, execute, API

def check_spectral():
    x=np.random.default_rng(8).random((721,801,4),dtype=np.float32)
    r,g,b,n=x.transpose(2,0,1)
    refs=(2*g-r-b,(n-r)/(n+r),(g-n)/(g+n),(n-g)/(g+n),1.5*(n-r)/(n+r+.5))
    for op,ref in zip(NAMES,refs):
        values,t=spectral(x,op)
        assert len(t)==4 and min(t)>0
        np.testing.assert_allclose(values,ref,atol=1e-6)
    a=np.array([[0,np.nan,1]],np.float32)
    np.testing.assert_allclose(ndvi(a,a),[[np.nan,np.nan,0]],equal_nan=True)
    assert requests.post(API+"/lab/spectral?op=9",data=b"123",timeout=10).status_code==400

def check_roads():
    a=np.zeros((35,35),np.uint8)
    a[[5,29],5:30]=255
    a[5:30,[5,29]]=255
    buf=io.BytesIO()
    Image.fromarray(a).save(buf,format="PNG")
    def search(radius):
        r=execute("road",buf.getvalue(),dict(sx=5,sy=5,ex=29,ey=5,bx=17,by=5,r=radius))
        assert Image.open(io.BytesIO(r.content)).size==(35,35)
        return [float(x) for x in r.headers["X-Network"].split(",")]
    result=search(1)
    assert result[5]==24 and result[6]>24
    assert search(25)[6]==-1

if __name__=="__main__":
    check_spectral()
    check_roads()
    print("Passed: five indices, chunk boundary, NoData, invalid input, detour and disconnection")
