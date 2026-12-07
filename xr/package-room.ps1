param([Parameter(Mandatory)][string]$ConstructRoot, [string]$Destination = (Join-Path $PSScriptRoot '..\xreal-room'))
$ErrorActionPreference = 'Stop'
$basalt = Join-Path $ConstructRoot 'third_party\basalt'
$build = Join-Path $basalt 'build'
$vcpkg = Join-Path $build 'vcpkg_installed\x64-windows'
$licenses = Join-Path $Destination 'licenses'
New-Item -ItemType Directory -Force $licenses | Out-Null
Copy-Item -LiteralPath (Join-Path $build 'basalt.dll') -Destination $Destination
foreach ($name in 'fmt','tbb12','zlib1','opencv_core4','opencv_imgproc4','opencv_features2d4','opencv_flann4') {
    Copy-Item -LiteralPath (Join-Path $vcpkg "bin\$name.dll") -Destination $Destination
}
Copy-Item -LiteralPath (Join-Path $basalt 'data\msd\msdmo_config.json') -Destination $Destination
Copy-Item -LiteralPath (Join-Path $basalt 'LICENSE') -Destination (Join-Path $licenses 'basalt.txt')
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'vit\LICENSE') -Destination (Join-Path $licenses 'vit.txt')
foreach ($name in 'fmt','tbb','zlib','opencv4') {
    Copy-Item -LiteralPath (Join-Path $vcpkg "share\$name\copyright") -Destination (Join-Path $licenses "$name.txt")
}
