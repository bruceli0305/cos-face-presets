param([switch]$Test, [string]$MSBuildPath)
$ErrorActionPreference = 'Stop'

$sdkDir = Join-Path $PSScriptRoot 'build/sdk'
New-Item -ItemType Directory -Path $sdkDir -Force | Out-Null
$sdk = Join-Path $sdkDir 'Nexus.h'
$license = Join-Path $sdkDir 'LICENSE'
$sharedSdk = Join-Path $PSScriptRoot '../RotationAssistant/build/sdk/Nexus.h'
$source = 'https://raw.githubusercontent.com/RaidcoreGG/Nexus-API/9b2c53df86c00db6495642bfcff2d0611bd957ef'
if (-not (Test-Path -LiteralPath $sdk)) {
    if (Test-Path -LiteralPath $sharedSdk) {
        Copy-Item -LiteralPath $sharedSdk -Destination $sdk
    } else {
        Invoke-WebRequest -Uri "$source/Nexus.h" -OutFile $sdk
    }
}
if ((Get-FileHash -LiteralPath $sdk).Hash -ne 'E2F01E724309EA1E8F6F2B9D672E1EB801C5C582977A38152C87B9375B1FBEC3') {
    throw 'Nexus SDK hash mismatch.'
}
if (-not (Test-Path -LiteralPath $license)) {
    if (Test-Path -LiteralPath "$sharedSdk.LICENSE") {
        Copy-Item -LiteralPath "$sharedSdk.LICENSE" -Destination $license
    } else {
        Invoke-WebRequest -Uri "$source/LICENSE" -OutFile $license
    }
}
$imgui = Join-Path $PSScriptRoot '../RotationAssistant/vendor/imgui'
$manifest = Get-Content -LiteralPath (Join-Path $imgui 'manifest.json') -Raw | ConvertFrom-Json
if ($manifest.version -ne '1.80' -or $manifest.revision -ne '58075c4414b985b352d10718b02a8c43f25efd7c') {
    throw 'Unexpected ImGui ABI.'
}
foreach ($file in $manifest.files) {
    if ((Get-FileHash -LiteralPath (Join-Path $imgui $file.file)).Hash -ne $file.sha256) {
        throw "ImGui hash mismatch: $($file.file)"
    }
}
@(
    'Nexus API'
    (Get-Content -LiteralPath $license -Raw).TrimEnd()
    ''
    'Dear ImGui'
    (Get-Content -LiteralPath (Join-Path $imgui 'LICENSE.txt') -Raw).TrimEnd()
) | Set-Content -LiteralPath (Join-Path $PSScriptRoot 'build/THIRD-PARTY-NOTICES.txt') -Encoding utf8

$msbuild = $MSBuildPath
if (-not $msbuild) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $msbuild = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
}
if (-not $msbuild) { throw 'C++ MSBuild unavailable. Supply -MSBuildPath.' }
$project = Join-Path $PSScriptRoot 'CoSFacePresets.vcxproj'
& $msbuild $project /p:Configuration=Release /p:Platform=x64 /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { throw 'CoS Face Presets build failed.' }
if ($Test) {
    & $msbuild $project /p:Configuration=Release /p:Platform=x64 /p:TestHost=true /v:minimal /nologo
    if ($LASTEXITCODE -ne 0) { throw 'CoS Face Presets test host build failed.' }
    & (Join-Path $PSScriptRoot 'build/CoSFacePresetsTests.exe') (Join-Path $PSScriptRoot 'build/CoSFacePresets.dll')
    if ($LASTEXITCODE -ne 0) { throw 'CoS Face Presets tests failed.' }
}
