$ErrorActionPreference="Stop"
$root=Split-Path -Parent $PSScriptRoot
Set-Location $root
$python=Join-Path $root "build/gis-env/Scripts/python.exe"
if (!(Test-Path $python)){py -3 -m venv build/gis-env}
& $python -m pip install -r requirements-gis.txt
if ($LASTEXITCODE){throw "GIS dependency installation failed"}
& $python -m streamlit run python/gis_app.py --server.address 127.0.0.1 --server.port 8501 --server.headless true --browser.gatherUsageStats false
