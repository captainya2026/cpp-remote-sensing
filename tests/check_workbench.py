"""Run with the local server and an existing Ames three-layer sample."""
import requests,io,json,numpy as np
from rasterio.io import MemoryFile
from rasterio.transform import from_origin
from PIL import Image
u="http://127.0.0.1:8080/survey"
files=[]
for j in range(3):
 with MemoryFile() as mem:
    with mem.open(driver="GTiff",width=10,height=1,count=4,dtype="uint16",crs="EPSG:4326",transform=from_origin(0,1,1,1)) as ds:
        ds.write(np.full((1,10),10,dtype="uint16"),3)
        ds.write(np.random.default_rng(j).integers(15,75,(1,10),dtype="uint16"),4)
    files.append(('series',(f'2022-06-0{j+1}.tif',mem.read())))
geo=json.dumps({"features":[{"properties":{"plot":str(i)},"geometry":{"type":"Polygon","coordinates":[[[i,0],[i+1,0],[i+1,1],[i,1],[i,0]]]}} for i in range(10)]})
csv="plot,crop,yield_kg_ha\n"+"".join(f"{i},{'玉米' if i<4 else '大豆'},{5200+i}\n" for i in range(8))+"8,,\n9,,\n"
r=requests.post(u+'/farm',files=files+[('plots',('plots.geojson',geo)),('labels',('labels.csv',csv.encode()))],timeout=40)
assert "决策树" in r.content.decode() and "5201.3" in r.content.decode()
assert r.ok
assert requests.post(u+'/farm',files=files[:1]).status_code==400
a=io.BytesIO()
Image.new("L",(1536,1152),0).save(a,'PNG')
r=requests.post(u,files={"truth":("truth.png",a.getvalue())},timeout=90)

assert r.ok and b'IoU' in r.content
r=requests.post(u+'/farm',files={'k':(None,'3')},timeout=90)
assert r.ok and '646.91' in r.content.decode() and '<svg' in r.content.decode()
print("Urban, agriculture and invalid input checks passed")
