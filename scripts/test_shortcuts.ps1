$ErrorActionPreference = 'Stop'
$runner = 'C:\Users\RinCynar\Qt\6.11.2\mingw_64\bin\qmltestrunner.exe'
$env:QML_XHR_ALLOW_FILE_READ = '1'
$env:QT_QPA_PLATFORM = 'offscreen'
& $runner -o - -txt -import (Join-Path $PSScriptRoot '../tests/shortcuts') -input (Join-Path $PSScriptRoot '../tests/shortcuts')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Output 'Playback shortcut Qt key-event tests passed.'
