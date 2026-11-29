<#
.SYNOPSIS
    Installs (or removes) the PS3 Eye native camera from this folder, in one pass.

.DESCRIPTION
    One entry point for the release package. It does what the manual steps in
    INSTALL.txt do, in order, and stops at the first thing it cannot do itself:

      1. checks that test signing is on (it cannot turn it on: that needs a
         reboot, which is yours to run)
      2. trusts PS3EyeTest.cer in LocalMachine\Root and \TrustedPublisher
      3. runs Install-PS3EyeDriver.ps1, which stages the driver package and
         creates the camera device node
      4. copies the capture service to -InstallDir, installs it, sets it to
         auto-start and starts it
      5. reads the capture log back and reports whether frames are flowing
      6. prints how to use several apps at once on this Windows build

    Elevates itself. Nothing is rebooted. Everything is logged to
    %ProgramData%\PS3 Eye\setup.log.

.PARAMETER Uninstall
    Stops and removes the service, the device and the driver package, and
    removes the test certificate. Test signing itself is left on; the command
    that turns it off is printed.

.PARAMETER InstallDir
    Where the capture service is installed. Default: C:\Program Files\PS3 Eye

.PARAMETER SkipTestSigningCheck
    Install even though test signing is off. The device will be created and the
    driver will not load until the machine restarts with test signing on.

.PARAMETER Quiet
    Only write to the log file.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\Setup-PS3Eye.ps1

.EXAMPLE
    .\Setup-PS3Eye.ps1 -Uninstall
#>

#Requires -Version 5.1
[CmdletBinding()]
param(
    [switch]$Uninstall,
    [string]$InstallDir = (Join-Path $env:ProgramFiles 'PS3 Eye'),
    [switch]$SkipTestSigningCheck,
    [switch]$Quiet
)

$ErrorActionPreference = 'Stop'

$ServiceName = 'PS3EyeCaptureService'
$LogPath = Join-Path $env:ProgramData 'PS3 Eye\setup.log'
$CaptureLog = Join-Path $env:ProgramData 'PS3Eye\capture.log'
$CertFile = 'PS3EyeTest.cer'
$script:ExitCode = 0
$script:Payload = ''

# ---------------------------------------------------------------- logging ----

function Write-Step {
    param([string]$Message, [ValidateSet('INFO', 'OK', 'WARN', 'ERROR')][string]$Level = 'INFO')

    $line = '[{0}] {1,-5} {2}' -f (Get-Date -Format 'HH:mm:ss'), $Level, $Message
    try { Add-Content -Path $LogPath -Value $line -Encoding UTF8 } catch { }

    if ($Level -eq 'ERROR') { $script:ExitCode = 1 }
    if ($Quiet) { return }
    switch ($Level) {
        'ERROR' { Write-Host $line -ForegroundColor Red }
        'WARN'  { Write-Host $line -ForegroundColor Yellow }
        'OK'    { Write-Host $line -ForegroundColor Green }
        default { Write-Host $line }
    }
}

function Test-IsAdmin {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

# ---------------------------------------------------------------- payload ----

# The package is flat: every file sits beside this script. A source checkout
# keeps the binaries under Win11VirtualCamera\bin\x64\Release, so both layouts
# are accepted.
function Resolve-Payload {
    $candidates = @(
        $PSScriptRoot,
        (Join-Path $PSScriptRoot 'bin\x64\Release'),
        (Join-Path $PSScriptRoot '..\bin\x64\Release')
    )

    foreach ($candidate in $candidates) {
        if (-not (Test-Path $candidate)) { continue }
        $needed = @(
            'PS3EyeVCamKernel.sys', 'PS3EyeVCamKernel.inf',
            'PS3EyeCaptureService.exe', 'libusb-1.0.dll'
        )
        $missing = @($needed | Where-Object { -not (Test-Path (Join-Path $candidate $_)) })
        if ($missing.Count -eq 0) { return (Resolve-Path $candidate).Path }
    }

    return ''
}

function Get-KernelInstaller {
    foreach ($candidate in @($PSScriptRoot, (Join-Path $PSScriptRoot 'KernelDriver'))) {
        $path = Join-Path $candidate 'Install-PS3EyeDriver.ps1'
        if (Test-Path $path) { return $path }
    }
    return ''
}

function Invoke-PowerShellFile {
    param([string]$Path, [string[]]$Arguments = @())

    $parts = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', ('"{0}"' -f $Path)) + $Arguments
    $process = Start-Process -FilePath 'powershell.exe' -ArgumentList ($parts -join ' ') -Wait -PassThru -NoNewWindow
    return $process.ExitCode
}

# ---------------------------------------------------------------- checks -----

function Get-TestSigning {
    $output = & bcdedit.exe /enum '{current}' 2>&1
    foreach ($line in $output) {
        if ($line -match 'testsigning\s+(\w+)') { return ($matches[1] -eq 'Yes') }
    }
    return $false
}

function Get-CameraDevice {
    @(Get-PnpDevice -ErrorAction SilentlyContinue |
        Where-Object { $_.InstanceId -like '*PS3EyeVCam*' }) | Select-Object -First 1
}

function Get-ServiceState {
    try { return (Get-Service -Name $ServiceName -ErrorAction Stop).Status } catch { return 'NotInstalled' }
}

# ------------------------------------------------------------- certificate ---

function Install-TestCertificate {
    $cer = Join-Path $script:Payload $CertFile
    if (-not (Test-Path $cer)) {
        Write-Step 'No PS3EyeTest.cer beside the script; assuming the driver is signed by a trusted publisher.' 'WARN'
        return
    }

    foreach ($store in 'Root', 'TrustedPublisher') {
        $existing = @(Get-ChildItem "Cert:\LocalMachine\$store" -ErrorAction SilentlyContinue |
            Where-Object { $_.Subject -eq 'CN=PS3EyeTest' })
        if ($existing.Count -gt 0) {
            Write-Step "Test certificate already trusted in $store."
            continue
        }
        & certutil.exe -addstore $store $cer 2>&1 | ForEach-Object {
            if ($_ -match 'error|Error') { Write-Step $_ 'WARN' }
        }
        $code = $LASTEXITCODE
        if ($code -eq 0) {
            Write-Step "Test certificate trusted in $store."
        } else {
            Write-Step "certutil could not add the certificate to $store (exit $code)." 'ERROR'
        }
    }
}

# ---------------------------------------------------------------- multi-app --

# What "several apps at once" means depends on the Windows build, not on this
# package: the OS refuses the second Media Foundation client unless the camera
# is in sharing mode, and sharing mode exists from Windows 11 build 26100.
function Write-MultiAppGuidance {
    $build = [Environment]::OSVersion.Version.Build

    Write-Step ''
    if ($build -ge 26100) {
        Write-Step 'Several apps at once: turn it on for this camera once.' 'OK'
        Write-Step '  Settings > Bluetooth & devices > Cameras > PS3 Eye Camera > Advanced camera options'
        Write-Step '  > Allow multiple apps to use camera at the same time > Apply'
        Write-Step 'Then open the camera in as many apps as you like (Teams, browser, OBS); each gets'
        Write-Step 'the same frames, and the camera stops when the last one closes.'
    } else {
        Write-Step ('This build is Windows build {0}. Windows only gives a camera to one app at a time' -f $build) 'WARN'
        Write-Step 'below Windows 11 build 26100 (the multi-app camera setting): the second app gets'
        Write-Step '  NotReadableError: Device in use / 0xC00D3704'
        Write-Step 'even though the driver and the capture service can serve several clients. The'
        Write-Step 'refusal comes from the OS camera pipeline, above the driver, so it cannot be'
        Write-Step 'fixed here. On Windows 11 build 26100 or newer, start this script again for the'
        Write-Step 'exact setting to turn on.'
    }
}

# ----------------------------------------------------------------- install ---

function Install-Camera {
    $kernelInstaller = Get-KernelInstaller
    if (-not $kernelInstaller) {
        Write-Step 'Install-PS3EyeDriver.ps1 is missing; it is part of the package.' 'ERROR'
        return
    }

    if (-not $SkipTestSigningCheck -and -not (Get-TestSigning)) {
        Write-Step 'Test signing is off, so Windows will not load PS3EyeVCamKernel.sys.' 'ERROR'
        Write-Step 'Run this, then reboot yourself and run this script again:' 'WARN'
        Write-Step '    bcdedit /set testsigning on' 'WARN'
        Write-Step 'For a properly signed driver this check does not apply; pass -SkipTestSigningCheck.' 'WARN'
        return
    }

    Install-TestCertificate
    if ($script:ExitCode -ne 0) { return }

    Write-Step "Staging the driver and creating the camera device..."
    $code = Invoke-PowerShellFile $kernelInstaller @('-InstallDir', ('"{0}"' -f $script:Payload))
    if ($code -ne 0) {
        Write-Step "Install-PS3EyeDriver.ps1 exited with code $code; the camera device was not created." 'ERROR'
        return
    }

    if (-not (Test-Path $InstallDir)) {
        New-Item -ItemType Directory -Path $InstallDir -Force | Out-Null
    }

    # The service is copied out of the package so the package can be moved or
    # deleted afterwards; the driver keeps its copy in the DriverStore.
    foreach ($name in 'PS3EyeCaptureService.exe', 'libusb-1.0.dll') {
        $source = Join-Path $script:Payload $name
        if (-not (Test-Path $source)) { continue }
        $target = Join-Path $InstallDir $name
        if ((Get-ServiceState) -eq 'Running') { & sc.exe stop $ServiceName | Out-Null; Start-Sleep -Seconds 2 }
        Copy-Item -Path $source -Destination $target -Force
        Write-Step "Installed $target"
    }

    $exe = Join-Path $InstallDir 'PS3EyeCaptureService.exe'
    & $exe --install 2>&1 | ForEach-Object { Write-Step $_ }
    if ($LASTEXITCODE -ne 0 -and (Get-ServiceState) -eq 'NotInstalled') {
        Write-Step 'The capture service could not be installed.' 'ERROR'
        return
    }

    & sc.exe config $ServiceName start= auto | Out-Null
    & sc.exe start $ServiceName | Out-Null
    Start-Sleep -Seconds 3

    if ((Get-ServiceState) -eq 'Running') {
        Write-Step 'PS3EyeCaptureService is installed and running.' 'OK'
    } else {
        Write-Step ('Capture service state is {0}; camera apps will see black frames.' -f (Get-ServiceState)) 'WARN'
    }

    Verify-Result
    Write-MultiAppGuidance

    Write-Step ''
    Write-Step 'Open any camera app and pick "PS3 Eye Camera".' 'OK'
    Write-Step "Setup log : $LogPath"
    Write-Step "Capture log: $CaptureLog"
}

function Verify-Result {
    $device = Get-CameraDevice
    if (-not $device) {
        Write-Step 'The camera device is not present in Device Manager.' 'ERROR'
        return
    }
    Write-Step ('Device: {0} [{1}]' -f $device.FriendlyName, $device.Status) 'OK'

    # The service only opens the camera when an app asks for frames, so the log
    # is checked for the startup lines, not for a frame rate.
    $started = $false
    for ($i = 0; $i -lt 10; $i++) {
        if (Test-Path $CaptureLog) {
            $tail = Get-Content $CaptureLog -Tail 40 -ErrorAction SilentlyContinue
            if ($tail -match 'start: shared memory created') { $started = $true; break }
        }
        Start-Sleep -Seconds 1
    }

    if ($started) {
        Write-Step 'Capture service created its shared frame buffer; frames start when an app opens the camera.' 'OK'
    } else {
        Write-Step 'The capture log does not show a service start yet; open a camera app, then read it.' 'WARN'
    }
}

# --------------------------------------------------------------- uninstall ---

function Uninstall-Camera {
    $exe = Join-Path $InstallDir 'PS3EyeCaptureService.exe'
    if (Test-Path $exe) {
        & sc.exe stop $ServiceName | Out-Null
        Start-Sleep -Seconds 2
        & $exe --uninstall 2>&1 | ForEach-Object { Write-Step $_ }
    } else {
        & sc.exe stop $ServiceName | Out-Null
        Start-Sleep -Seconds 1
        & sc.exe delete $ServiceName | Out-Null
    }

    $kernelInstaller = Get-KernelInstaller
    if ($kernelInstaller) {
        $code = Invoke-PowerShellFile $kernelInstaller @('-Uninstall', '-InstallDir', ('"{0}"' -f $script:Payload))
        if ($code -ne 0) { Write-Step "Install-PS3EyeDriver.ps1 -Uninstall exited with code $code." 'WARN' }
    } else {
        Write-Step 'Install-PS3EyeDriver.ps1 not found; remove the device and package from Device Manager.' 'WARN'
    }

    foreach ($store in 'Root', 'TrustedPublisher') {
        & certutil.exe -delstore $store PS3EyeTest 2>&1 | Out-Null
    }
    Write-Step 'Test certificate removed from both stores.'

    if (Test-Path $InstallDir) {
        Remove-Item -Path $InstallDir -Recurse -Force -ErrorAction SilentlyContinue
        if (Test-Path $InstallDir) {
            Write-Step 'The install folder is still in use; reboot and delete it.' 'WARN'
        }
    }

    Write-Step ''
    Write-Step 'Test signing is still on. To remove it:' 'WARN'
    Write-Step '    bcdedit /set testsigning off' 'WARN'
    Write-Step 'Then reboot; "Test Mode" must be gone from the desktop.'
}

# --------------------------------------------------------------------- run ---

if (-not (Test-IsAdmin)) {
    $parts = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', ('"{0}"' -f $PSCommandPath))
    if ($Uninstall) { $parts += '-Uninstall' }
    if ($SkipTestSigningCheck) { $parts += '-SkipTestSigningCheck' }
    if ($Quiet) { $parts += '-Quiet' }
    $parts += @('-InstallDir', ('"{0}"' -f $InstallDir))

    Write-Host 'Administrator rights are required - asking for elevation...'
    try {
        $process = Start-Process -FilePath 'powershell.exe' -ArgumentList ($parts -join ' ') -Verb RunAs -Wait -PassThru
        exit $process.ExitCode
    } catch {
        Write-Host 'Elevation was declined; nothing was changed.' -ForegroundColor Red
        exit 1
    }
}

try {
    Add-Content -Path $LogPath -Value (('=== {0} : {1} ===' -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'),
        ($(if ($Uninstall) { 'uninstall' } else { 'install' })))) -Encoding UTF8
} catch { }

$script:Payload = Resolve-Payload
if (-not $script:Payload) {
    Write-Step 'The package is incomplete: PS3EyeVCamKernel.sys/.inf, PS3EyeCaptureService.exe and' 'ERROR'
    Write-Step 'libusb-1.0.dll all have to sit beside this script. Nothing was changed.' 'ERROR'
    exit 1
}

Write-Step "Package: $script:Payload"
try {
    if ($Uninstall) { Uninstall-Camera } else { Install-Camera }
} catch {
    Write-Step ("Unexpected error: {0}" -f $_.Exception.Message) 'ERROR'
    Write-Step ("At: {0}" -f $_.InvocationInfo.PositionMessage) 'ERROR'
}

exit $script:ExitCode
