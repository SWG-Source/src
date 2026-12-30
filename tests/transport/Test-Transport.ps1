#requires -Version 7.5
param(
    [Parameter(Mandatory)][string]$Win64Root,
    [switch]$BuildOnly,
    [string]$VcVars = "$env:ProgramFiles\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false # inspect intentional handshake failures below
$u = (Resolve-Path "$PSScriptRoot/../../external/3rd/library/soePlatform/ChatAPI/utils/UdpLibrary").Path
$v = (Resolve-Path "$Win64Root/src/external/3rd/library/soePlatform/ChatAPI2/ChatAPI/utils/UdpLibrary").Path
$d = $PSScriptRoot
$vs = (Resolve-Path $VcVars).Path

function Get-ProbePackage($url, $file, $expected) {
    curl.exe --fail --silent --show-error --location --retry 2 --max-time 90 --proto '=https' $url -o $file
    if ($LASTEXITCODE -or (Get-FileHash $file).Hash -ne $expected) {throw "Cannot verify $file"}
}

function Invoke-TransportPair([string]$Protocol='swg-test-v1',[string]$Trust='server.crt', [string]$Name='localhost', [string]$Reject='') {
    $role = if ($Protocol -eq "wrong-role") {"swg-test-v1"} else {$Protocol}
    Write-Host "Testing $Protocol with $Trust for $Name"
    $id = docker run -d -e "CERTNAME=$Name" -e "ROLE=$role" -p 127.0.0.1::44455/udp -v "${PWD}:/work:ro" --tmpfs /run/probe -w /run/probe gcc:14 bash -ec '
        openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj "/CN=$CERTNAME" -addext "subjectAltName=DNS:$CERTNAME" -keyout server.key -out server.crt 2>/dev/null
        openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj /CN=other -keyout other.key -out other.crt 2>/dev/null
        LD_LIBRARY_PATH=/work/usr/lib/x86_64-linux-gnu exec /work/probe server 44455 unused "$ROLE"'
    if ($LASTEXITCODE) {throw 'Container failed'}
    try {
        for ($i=0; $i -lt 30; $i++) {
            if ((docker logs $id 2>&1) -contains 'listening') {break}
            Start-Sleep -Milliseconds 200
        }
        if ($i -eq 30) { docker logs $id; throw 'Not ready' }
        docker exec $id cat "/run/probe/$Trust" | Set-Content -Encoding ascii $Trust
        if ($LASTEXITCODE) {throw 'Missing test certificate'}
        $port=(docker port $id 44455/udp).Split(':')[-1]
        $output=./probe.exe client $port $Trust $Protocol 2>&1
        $result=$LASTEXITCODE
        $output
        if (!$Reject) {
            if ($result -ne 0) {docker logs $id; throw "Client failed $result"}
            $status=docker wait $id
            docker logs $id
            if ($status -ne '0') {throw 'Server failed'}
        } elseif ($result -ne 1 -or "$output" -notmatch 'secure handshake failed' -or "$output" -notmatch $Reject -or "$output" -match 'QUIC connected') {
            throw "Expected handshake rejection $Reject"
        } else {Write-Host 'PASS rejected before SWG handshake'}
    } finally {docker rm -f $id | Out-Null}
}

$work = New-Item -ItemType Directory (Join-Path $env:TEMP ("swg-transport-" + [guid]::NewGuid().ToString('N')))
Push-Location $work
try {
    $pkg = 'microsoft.native.quic.msquic.openssl'
    Get-ProbePackage "https://api.nuget.org/v3-flatcontainer/$pkg/2.6.5/$pkg.2.6.5.nupkg" client.zip '60B524E059BD6BE05838171866F3DA9F8B16746FBB4D07688836EE113415C20A'
    Get-ProbePackage 'https://packages.microsoft.com/debian/13/prod/pool/main/libm/libmsquic/libmsquic_2.6.5_amd64.deb' linux.deb '9F11C1EC49C1B34A562FF7987A10BC35968FF3462B7D3E1BBCEEC654B2335F02'
    Get-ProbePackage 'https://deb.debian.org/debian/pool/main/n/numactl/libnuma1_2.0.19-1_amd64.deb' numa.deb 'E578583F73F8208564E5035B18AA729C441FC7ECB389C666923552E123F4D655'
    $headers = 'https://raw.githubusercontent.com/microsoft/msquic/v2.6.5/src/inc'
    Get-ProbePackage "$headers/msquic_posix.h" msquic_posix.h 'A0E11C5EB1A4BBD5E18E4F7A381DD024064DF2EE76ED555B49C0B8A66C15F526'
    Get-ProbePackage "$headers/quic_sal_stub.h" quic_sal_stub.h '8849135A95FEE2A49373E168C12A89380DE46E23C2136E6B0597394D09A9614C'
    tar.exe -xf client.zip build/native/include build/native/bin/x64/msquic.dll build/native/lib/x64/msquic.lib
    if ($LASTEXITCODE) {throw 'Package extraction failed'}
    Copy-Item build/native/include/msquic.h .
    # Keep vendor sources intact. The VS 18 optimizer raised C1001 on these legacy sources.
    $files=(Get-ChildItem "$v/*.cpp" | Where-Object Name -ne UdpDriverLinux.cpp | ForEach-Object {'"'+$_.FullName+'"'}) -join ' '
    cmd.exe /c "call `"$vs`" >nul && cl /nologo /EHsc /Od /std:c++17 /DWIN32 /DNDEBUG /FIstdio.h /Ibuild/native/include /I`"$v`" `"$d/Probe.cpp`" $files /Fe:probe.exe /link build/native/lib/x64/msquic.lib ws2_32.lib winmm.lib" | Select-String 'error|warning'
    if ($LASTEXITCODE) {throw 'Win64 build failed'}
    Copy-Item build/native/bin/x64/msquic.dll . -Force
    docker run --rm --network none -v "${u}:/udp:ro" -v "${d}:/src:ro" -v "${PWD}:/work" -w /work gcc:14 bash -ec 'dpkg-deb -x linux.deb .; dpkg-deb -x numa.deb .; g++ -std=c++17 -Wno-write-strings -pthread -DNDEBUG -I. -I/udp /src/Probe.cpp /udp/*.cpp usr/lib/x86_64-linux-gnu/libmsquic.so.2.6.5 -Wl,-rpath-link,usr/lib/x86_64-linux-gnu -lcurl -o probe'
    if ($LASTEXITCODE) {throw 'Linux build failed'}
    if ($BuildOnly) { return }
    Invoke-TransportPair -Protocol legacy
    Invoke-TransportPair
    Invoke-TransportPair -Protocol swg-multi-v1
    Invoke-TransportPair -Trust other.crt -Reject '0x80410130'
    Invoke-TransportPair -Name wrong.invalid -Reject '0x8041012a'
    Invoke-TransportPair -Protocol wrong-role -Reject '0x80410007'
} finally {
    Pop-Location
    Write-Host "Build artifacts: $work"
}
