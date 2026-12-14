"""Independent land-cover cross-check, never treated as field truth."""
import math
import numpy as np
import rasterio
from rasterio.io import MemoryFile
from rasterio.warp import transform_bounds
from rasterio.vrt import WarpedVRT
from affine import Affine

BASE = "https://esa-worldcover.s3.eu-central-1.amazonaws.com/v200/2021/map/"

def worldcover(src, shape):
    west,south,east,north=transform_bounds(src.crs,"EPSG:4326",*src.bounds)
    if east<=west or east-west>3 or north-south>3:
        raise ValueError("范围超出小样区限制")
    h,w=shape
    transform=src.transform*Affine.scale(src.width/w,src.height/h)
    out=np.zeros(shape,np.uint8)
    with rasterio.Env(GDAL_DISABLE_READDIR_ON_OPEN="EMPTY_DIR",GDAL_HTTP_TIMEOUT="10",
                      GDAL_HTTP_CONNECTTIMEOUT="5"):
        for lat in range(math.floor(south/3)*3,math.ceil(north/3)*3,3):
            for lon in range(math.floor(west/3)*3,math.ceil(east/3)*3,3):
                tile=f"{'N' if lat>=0 else 'S'}{abs(lat):02}{'E' if lon>=0 else 'W'}{abs(lon):03}"
                url=BASE+f"ESA_WorldCover_10m_2021_v200_{tile}_Map.tif"
                with rasterio.open(url) as ds, WarpedVRT(ds,crs=src.crs,transform=transform,
                        width=w,height=h,nodata=0) as vrt:
                    a=vrt.read(1)
                    out[a>0]=a[a>0]
    return out

def assess(row,raw):
    valid=np.ones_like(raw,bool)
    ref=None
    note="缺少空间参考，仅供目视复核"
    try:
        with MemoryFile(row["original"]) as f,f.open() as src:
            valid=src.dataset_mask(out_shape=raw.shape)>0
            if src.crs:
                note="未匹配 2021 年，仅显示模型候选"
                if str(row["captured"]).startswith("2021-"):
                    ref=worldcover(src,raw.shape)
    except (rasterio.errors.RasterioError,ValueError,OSError):
        note="空间参考或在线图层不可用，仅显示模型候选"
    if not valid.any():
        raise ValueError("影像没有有效像素")
    raw=raw & valid
    mask=raw
    stats={"模型":"FLAIR-INC 10+11","原始候选像素":int(raw.sum())}
    if ref is not None and np.any(valid & (ref>0)):
        common=valid & (ref>0)
        crop=(ref==40)&common
        mask=raw & crop
        stats.update({"参考耕地像素":int(crop.sum()),"公共有效像素":int(common.sum()),
                      "分歧比例":f"{(raw!=crop)[common].mean():.1%}"})
        note="双源一致区 · © ESA WorldCover 2021 v200 / Copernicus Sentinel · 10 m · CC BY 4.0"
    elif ref is not None:
        note="参考图无覆盖，仅显示模型候选"
    stats.update({"候选耕地像素":int(mask.sum()),"核验方式":note})
    if raw.sum() in (0,valid.sum()) or mask.sum()==0 or (ref is not None and np.any(valid & (ref>0)) and (raw!=crop)[common].mean()>.35):
        stats["复核提示"]="候选为空、模型整幅同类或双源分歧超过 35%，请核对实地标签。"
    return stats,mask
