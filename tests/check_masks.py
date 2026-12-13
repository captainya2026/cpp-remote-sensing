"""Integration checks against a running local backend. No catalog writes."""
import io
import requests
from PIL import Image

def png(row):
    image = Image.new("L", (len(row), 1))
    image.putdata(row)
    stream = io.BytesIO()
    image.save(stream, format="PNG")
    return stream.getvalue()

def compare(a, b):
    return requests.post("http://127.0.0.1:8080/api/masks/compare",
                         files={"first": png(a), "second": png(b)}, timeout=10)

same = compare([0,255], [0,255])
same.raise_for_status()
assert same.content == bytes([0,3])
cross = compare([255,255,0], [0,255,255])
cross.raise_for_status()
assert cross.content == bytes([2,3,1])
assert cross.headers["X-Class-3"] == "1" and cross.headers["X-Regions"] == "1"
assert compare([255], [255,0]).status_code == 422
assert compare([127], [255]).status_code == 422
print("Four mask regression checks passed.")
