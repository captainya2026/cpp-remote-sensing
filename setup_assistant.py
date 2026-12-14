"""Optional Windows x64 local assistant. Run with the GIS Python environment."""
from pathlib import Path
import hashlib
import io
import zipfile
import requests

ROOT=Path(__file__).resolve().parent
def fetch(url,digest):
    r=requests.get(url,stream=True,timeout=100)
    r.raise_for_status()
    h=hashlib.sha256()
    for chunk in r.iter_content(1048576):
        h.update(chunk)
        yield chunk
    if h.hexdigest()!=digest:
        raise ValueError("SHA-256 mismatch")

if __name__=="__main__":
    model=ROOT/"models/qwen.gguf"
    model.parent.mkdir(exist_ok=True)
    temp=model.with_suffix(".part")
    with temp.open("wb") as f:
        for block in fetch("https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF/resolve/main/qwen2.5-0.5b-instruct-q4_k_m.gguf",
                           "74a4da8c9fdbcd15bd1f6d01d621410d31c6fc00986f5eb687824e7b93d7a9db"):
            f.write(block)
    temp.replace(model)
    archive=b"".join(fetch("https://github.com/ggml-org/llama.cpp/releases/download/b13265/llama-b13265-bin-win-cpu-x64.zip",
                           "58d46465abd3ba50f500fceeabefdee5f522251c2eb517ea2fb0c16a45bde392"))
    with zipfile.ZipFile(io.BytesIO(archive)) as z:
        z.extractall(ROOT/"build/llama")
