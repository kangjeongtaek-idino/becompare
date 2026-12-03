param([string]$OutputFile = "$PSScriptRoot\bcgui.exe")
$OutputFile = [System.IO.Path]::GetFullPath($OutputFile)
$ErrorActionPreference = 'Stop'
Set-Location "$PSScriptRoot\gui"
New-Item -ItemType Directory -Force ..\build | Out-Null
$mods = @('util','main','home')
$optional = 'folder','text','table','hex','pic','merge','pathbar','engine','rich','textlib','inflate','vtab','props','fmerge','settings','script','shell','conv','update','tcextra','export','export_xml','find','undo','fjournal','mem','lhist'
foreach ($extra in $optional) { if (Test-Path "$extra.asm") { $mods += $extra } }
$objs = @()
foreach ($m in $mods) {
  nasm -f win64 -I . "$m.asm" -o "..\build\$m.obj"
  if ($LASTEXITCODE) { exit $LASTEXITCODE }
  $objs += "..\build\$m.obj"
}
$defs = @()
foreach ($v in 'folder','text','table','hex','pic','merge') { if (-not (Test-Path "$v.asm")) { $defs += "-DSTUB_$v" } }
nasm -f win64 -I . @defs stubs.asm -o ..\build\stubs.obj
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objs += '..\build\stubs.obj'
windres res\app.rc -O coff -o ..\build\app.res.o
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objs += '..\build\app.res.o'
gcc -std=c11 -O2 -Wall -Wextra -c concurrency.c -o ..\build\concurrency.obj
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objs += '..\build\concurrency.obj'
gcc -std=c11 -O2 -Wall -Wextra -c help.c -o ..\build\help.obj
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objs += '..\build\help.obj'
gcc -std=c11 -O2 -Wall -Wextra -c recover.c -o ..\build\recover.obj
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objs += '..\build\recover.obj'
gcc -std=c11 -O2 -Wall -Wextra -c remote.c -o ..\build\remote.obj
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objs += '..\build\remote.obj'
gcc -std=c11 -O2 -Wall -Wextra -c compare_ui.c -o ..\build\compare_ui.obj
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objs += '..\build\compare_ui.obj'
gcc -std=c11 -O2 -Wall -Wextra -c tools.c -o ..\build\tools.obj
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objs += '..\build\tools.obj'
gcc -std=c11 -O2 -Wall -Wextra -c tool_port.c -o ..\build\tool_port.obj
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objs += '..\build\tool_port.obj'
gcc -std=c11 -O2 -Wall -Wextra -c tool_rand.c -o ..\build\tool_rand.obj
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objs += '..\build\tool_rand.obj'
gcc -std=c11 -O2 -Wall -Wextra -c tool_net.c -o ..\build\tool_net.obj
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objs += '..\build\tool_net.obj'
gcc -std=c11 -O2 -Wall -Wextra -c tool_hosts.c -o ..\build\tool_hosts.obj
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objs += '..\build\tool_hosts.obj'
gcc -std=c11 -O2 -Wall -Wextra -c tool_netcheck.c -o ..\build\tool_netcheck.obj
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objs += '..\build\tool_netcheck.obj'

gcc -mwindows @objs -o $OutputFile -luser32 -lgdi32 -lcomctl32 -lcomdlg32 -lshell32 -lole32 -loleaut32 -ldwmapi -lwininet -lgdiplus -luxtheme -lshlwapi -lversion -ladvapi32 -lnormaliz -lws2_32 -lsecur32 -lcrypt32 -liphlpapi -lbcrypt
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Host "built $OutputFile"
