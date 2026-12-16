"""Usage: python tests/check_portable.py path/to/RemoteLab.zip. Requires requests."""
import os,sys,tempfile,zipfile,subprocess,time
from pathlib import Path
import requests
base="http://127.0.0.1:18088"
def verify(root):
    def desk(op,text=""):
        r=requests.post(base+"/desk/"+op,data=text,timeout=30)
        r.raise_for_status()
        return r.json()
    for _ in range(80):
        if process.poll() is not None:raise RuntimeError("Server exited")
        try:
            requests.get(base+"/api/health",timeout=.5).raise_for_status()
            break
        except requests.ConnectionError:time.sleep(.2)
    assert desk("check")["images"]==0
    assert desk("sample","soy")["id"]==desk("sample","soy")["id"]==1
    assert desk("search","{}")[0]["bands"]==5
    assert desk("farm")["metrics"]["count"]==15
    assert len(desk("farm",(root/"web/plots.csv").read_bytes())["rows"])==2
    from concurrent.futures import ThreadPoolExecutor
    def submit(index):
        response=requests.post(base+"/api/native/submit",json=dict(name="batch-"+str(index),image=1),timeout=30)
        response.raise_for_status()
        return response.json()
    with ThreadPoolExecutor(max_workers=3) as pool:
        submissions=list(pool.map(submit,range(3)))
    keys=[("B" if k=="建筑物提取" else "S")+str(v) for r in submissions for k,v in r["jobs"].items()]
    assert len(set(keys))==9,keys
    for _ in range(180):
        states={r["key"]:r["status"] for r in requests.post(base+"/desk/history",timeout=30).json()}
        if all(states.get(k) in ("completed","完成") for k in keys):break
        time.sleep(1)
    else:raise AssertionError(states)
    print("Concurrent tasks passed",keys,flush=True)
    assert desk("check")["foreign"]==0
    assert (root/desk("backup")["file"]).exists()

with tempfile.TemporaryDirectory(prefix="演示 ") as tmp:
    with zipfile.ZipFile(sys.argv[1]) as z:
        assert not any(n.endswith((".sqlite3",".py",".pyd",".pyc")) for n in z.namelist())
        z.extractall(tmp)
    root=Path(tmp)/"RemoteLab"
    env={k:v for k,v in os.environ.items() if not k.upper().startswith(("PYTHON","GDAL","PROJ","OPENCV","REMOTE_"))}
    env.update(PATH=r"C:\Windows\System32;C:\Windows",REMOTE_HEADLESS="1")
    process=subprocess.Popen([root/"RemoteLab.exe"],cwd=tmp,env=env)
    try:verify(root)
    finally:process.terminate();process.wait(timeout=10)
