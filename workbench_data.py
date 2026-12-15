"""Local raster and catalog adapter for the C++ workbench. No browser rendering."""
from pathlib import Path
import io
import json
import sys
import time
import math

def urban(root):
    import survey_engine as e
    from studio import projects, submit, COLORS, read
    db=e.connect()
    entries=projects(db)
    selected=int((root/'project').read_text())
    if (root/'upload').exists():
        response=e.requests.post(e.API+'/catalog',files={'image':('survey.tif',(root/'upload').read_bytes())},
            data={'date':(root/'date').read_text(),'area':'','name':(root/'name').read_text(encoding='utf8')},timeout=60)
        response.raise_for_status()
        image=response.json()['image_id']
    elif selected:
        image=None
    else:
        image=e.download(db,e.MIXED,'2021-08-18')
        selected=next((p['id'] for p in entries if p['image']==image and len(json.loads(p['jobs']))==3),0)
    if not selected:
        selected=submit(db,(root/'name').read_text(encoding='utf8'),image,list(COLORS))
    p=next((p for p in projects(db) if p['id']==selected),None)
    if p is None:raise ValueError("没有找到该项目编号")
    jobs=json.loads(p['jobs'])
    src=e.image(db,p['image'])
    (root/'title').write_text(f"P{selected} · {p['name']} · {src['name']}",encoding='utf8')
    (root/'base').write_bytes(src['preview'])
    for index,kind in enumerate(COLORS):
        tid=jobs.get(kind)
        if not isinstance(tid,int):raise ValueError("此项目缺少"+kind+"，请选择三项完整的项目")
        for _ in range(360):
            row=read(db,kind,tid)
            if not row or row['status'] in ('失败','failed'):raise ValueError(kind+"已删除或失败，请检查任务管理")
            if row['result']:break
            time.sleep(.5)
        else:raise ValueError("任务仍在运行，请稍后用项目编号查看")
        (root/str(index)).write_bytes(row['result'])

def farm(root):
    import pandas as pd
    if (root/'labels').exists():
        from practice import read_series
        files=[]
        for file in sorted(root.glob('*.tif')):
            buf=io.BytesIO(file.read_bytes())
            buf.name=file.name
            files.append(buf)
        x,data=read_series(files,io.BytesIO((root/'plots').read_bytes()),io.BytesIO((root/'labels').read_bytes()),
                          int((root/'red').read_text()),int((root/'nir').read_text()))
        truth=data
    else:
        from joint_farm import example
        x,data,truth=example()
    if len(data)>5000 or x.shape[1]>120:raise ValueError("最多支持 5000 个地块和 120 期观测")
    with (root/'series').open('w',encoding='utf8') as f:
        for i,v in x.iterrows():
            label=truth.loc[i,'crop']
            crop='' if pd.isna(label) else str(label).strip()
            key=str(i)
            if not key or any(c in key+crop for c in '\r\n\t'):raise ValueError("请检查地块编号与作物名称")
            y=truth.loc[i,'yield_kg_ha']
            if not all(math.isfinite(z) for z in v):raise ValueError("存在无效观测")
            f.write('\t'.join([key,crop,'-' if pd.isna(y) else str(float(y)),str(int(pd.isna(data.loc[i,'crop']))),*map(str,v)])+'\n')

if __name__=='__main__':
    root=Path(sys.argv[1])
    try:
        (urban if (root/'project').exists() else farm)(root)
    except Exception as exc:
        (root/'error').write_text(str(exc),encoding='utf8')
        sys.exit(1)
