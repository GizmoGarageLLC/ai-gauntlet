# Builds in C:\esp\gauntley_build, because ESP-IDF can't build from a folder with a space in its name.
# usage: build.ps1 [idf.py arguments]   e.g. build.ps1 build   |   build.ps1 -p COM5 flash
$src = Split-Path $PSScriptRoot; $dst = 'C:\esp\gauntley_build'
$env:IDF_TOOLS_PATH = 'C:\esp\t'  # keep this folder name short: the compiler's own paths must stay under 260 characters
$env:PYTHONUTF8 = "1"  # the speech model packer prints Chinese
$env:PYTHONPATH = $null; $env:VIRTUAL_ENV = $null; $env:MSYSTEM = $null
if (-not $env:MOSAICO_BSP) { $env:MOSAICO_BSP = 'C:/esp/esp-mosaico' }
. C:\esp\esp-idf\export.ps1 | Out-Null
robocopy "$src\main" "$dst\main" /MIR /NJH /NJS /NDL /NFL /NP | Out-Null
robocopy $src $dst CMakeLists.txt partitions.csv sdkconfig.defaults /NJH /NJS /NDL /NFL /NP | Out-Null
if (Test-Path "$src\dependencies.lock") { Copy-Item "$src\dependencies.lock" $dst }
Set-Location $dst
if ($args.Count -eq 0) { $args = @('build') }
idf.py --preview @args
$code = $LASTEXITCODE
if (Test-Path "$dst\dependencies.lock") { Copy-Item "$dst\dependencies.lock" $src }
exit $code
