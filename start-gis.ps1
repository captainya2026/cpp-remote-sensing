$ErrorActionPreference="Stop"
Set-Location $PSScriptRoot
$python=Join-Path $PSScriptRoot "build/gis-env/Scripts/python.exe"
if (!(Test-Path $python)){py -3 -m venv build/gis-env}
& $python -m pip install -r requirements-gis.txt
if ($LASTEXITCODE){throw "GIS dependency installation failed"}
& $python -m streamlit run gis_app.py --server.address 127.0.0.1 --server.port 8501 --server.headless true --browser.gatherUsageStats false
