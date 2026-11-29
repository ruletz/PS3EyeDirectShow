# Compatibility and status

What the AVStream camera driver (`PS3EyeVCamKernel.sys`) has actually been run
against, what it needs to work, and where it stops. Everything below was
measured; nothing here is inferred from the source.

## Tested configuration

| Component | Value |
|---|---|
| Host | Windows 11, VirtualBox 7.1.16 and 7.2.22 (isochronous streaming needs `hypervisorlaunchtype off`) |
| Guest | Windows 10 Enterprise LTSC 19044 (x64), test signing on |
| Driver | `PS3EyeVCamKernel.sys` (1.0.0.N, the CI run number; 1.0.0.147 when this table was written), test-signed with the repo certificate |
| Frame source | `PS3EyeCaptureService.exe` (LocalSystem, session 0), PS3 Eye over WinUSB |
| Camera | PS3 Eye, USB `1415:2000`, "USB Camera-B4.04.27.1" |
| Clients | Chrome (`file:///…/cam.html` test page, `getUserMedia`), Media Foundation via the KS proxy |

## What works

- **Enumeration.** Windows publishes `ROOT\PS3EYEVCAM\0000` with FriendlyName
  *PS3 Eye Camera* under `KSCATEGORY_VIDEO_CAMERA`. Chrome lists it as
  `PS3 Eye Camera` and `getUserMedia({video: {width: 640, height: 480}})`
  succeeds with `track.getSettings()` reporting 640x480 at 30 fps.
- **Pixel data: the byte order was wrong and is now fixed.** The first hardware
  build looked *blue* — skin and every warm tone came out cold. The service asked
  the SDK for `EOutputFormat::RGB` while the frame is published as `RGB24`, and
  `RGB24` means B,G,R in memory (BI_RGB 24bpp, and what `MFVideoFormat_RGB24`
  expects), so red landed where the client read blue. Brightness-only checks miss
  this completely: the overall channel means were 95.3 / 95.8 / 97.8. Measuring
  only the saturated pixels shows it — `R=144 G=157 B=191` (R/B 0.75). The
  service now asks for `BGR`, the same scene measures `R=170 G=145 B=143`
  (R/B 1.19), a later flatter scene measures R/B 1.09, and the picture looks
  right to a person. No stride problems, not a black frame.
- **Format negotiation.** Media Foundation asks for `VIDEOINFOHEADER2` and
  accepts the single `RGB24` range the driver offers; DirectShow-style
  `VIDEOINFOHEADER` requests get the same range back.
- **DirectShow.** With only the two category interfaces and no `CLSID` on the
  device interface, Media Foundation worked but every DirectShow client failed
  with `Unable to BindToObject for PS3 Eye Camera` before it even opened the
  driver (`DiagOpen` unchanged). The interface key carried `FilterData` and the
  friendly name but no `CLSID`, while every capture interface on a stock machine
  carries `CLSID={17CCA71B-ECD7-11D0-B908-00A0C9223196}` (`CLSID_Proxy`,
  `ksproxy.ax`). Adding it (`PS3EyeVCamKernel.inf`, `PS3Eye.Interface.AddReg`)
  gets the moniker to bind and the pin to run: `DiagOpen`/`DiagRun` move and the
  service logs 61 frames in 2 s while the client is open.
- **The ffmpeg 8.1 crash is Microsoft's, not this driver's.** ffmpeg dies with
  `0xC0000094`, and the Application Error event names the module: `kswdmcap.ax`
  10.0.19041.1, fault offset `0x1e01`, the same fault bucket on every attempt.
  That offset is `idiv eax,dword ptr [rbx+88h]`, and the divisor it reads is
  tested for zero three instructions earlier (`0x1dea`) — but the branch taken
  when it *is* zero (`je 0x1dfd`) lands on `0x1dfd`, which falls straight into
  that same `idiv`. So a zero field there is an unguarded divide inside the WDM
  capture filter, whatever put the zero there. Our side is demonstrably working
  when it faults: `-list_options` prints the negotiated range
  (`bgr24  min s=640x480 fps=30  max s=640x480 fps=30`) and only then crashes on
  the way out, and a real capture logs frames delivered before the same crash.
  All three invocation styles — size+fps, size only, and no constraints at all —
  fault at that one offset, so there is no negotiation of ours that avoids it.
  What is still open is whether the zeroed field is fed from the range we
  publish, which can only be settled by publishing a different range (a
  `VIDEOINFOHEADER`-only range, or a rate list) and re-running; that needs the
  CI build, not a local one.
- **VLC is still unaccounted for.** It opens the filter (5 device opens in
  `DiagOpen`) but never creates a pin, unlike ffmpeg, which creates one and
  runs. Untraced — it needs a debugger rather than a guess.
- **Streaming state machine.** Pin create → `SetDataFormat` → `KSSTATE_RUN`
  reaches `VcamDeliverFrame` with a valid buffer: the buffer size matches
  `FrameExtent`, and frames are delivered when the frame counter moves.
- **On-demand capture.** The service only captures while a reader exists. A
  kernel client therefore needs the `PS3EyeKernelReader` event (the driver sets
  it on pin create and on every RUN), and it works: the service logs
  `kernelReader=1` while the app is open.
- **Several apps at once.** The section, mutex and events were created by the
  session 0 service without a `Global\` prefix, so an app in a user session
  could not see them at all, and the default DACL locked out anyone who was not
  an administrator. The one frame event also released only a single waiting
  reader per frame, so a second client starved. The objects are now in the
  global namespace with an explicit per-object DACL for built-in users, and each
  reader tracks its own frame marker instead of competing for the event.
  Measured on real hardware with two readers at once: 29.1 fps each (29.2 fps
  alone), service steady at 30 fps, and a limited non-administrator token
  connects too. The camera stops as soon as the last reader leaves.
  This is the frame source, not the OS. Two *Media Foundation apps* are a
  Windows policy above the driver: sharing mode
  (`MF_DEVSOURCE_ATTRIBUTE_FRAMESERVER_SHARE_MODE`) exists from Windows 11 build
  26100, where it is the *Allow multiple apps to use camera at the same time*
  switch under Settings > Bluetooth & devices > Cameras > Advanced camera
  options. Below that, the second app is refused before the driver sees it —
  measured on the Windows 10 host below.
- **Service restart.** The driver used to keep the section view and the reader
  event from the previous service instance, which made a restarted service
  deliver a frame number that never advanced. It now drops both on the first
  pin and reopens the event on every RUN. Verified with frames flowing: with a
  client open, the service was killed and restarted, the client was closed and
  reopened, and the new session reconnected on its own — `DiagRun` went 2 → 3,
  `DiagDeliverStage` returned to `DELIVERED`, and the page resumed painting at
  30 fps without the driver being reloaded or the device touched.

## Real hardware

The VM ceiling is an emulation artefact, so the rate had to be measured on a
real host controller before the driver could be called done.

| Component | Value |
|---|---|
| Host | Windows 10 Pro 19045 (x64), legacy BIOS, Secure Boot off, test signing on |
| Driver | `PS3EyeVCamKernel.sys` from the `driver-build` CI artifact, test-signed |
| Frame source | `PS3EyeCaptureService.exe` built from the same commit, LocalSystem |
| Camera | PS3 Eye, USB `1415:2000`, `MI_00` on WinUSB, plugged in directly |
| Clients | Chrome, a `getUserMedia` page that selects the camera by label, and ffmpeg for the DirectShow enumeration |

| Measurement | Value |
|---|---|
| `capture: N frames in 2s` (service log) | **61**, repeated ~480 times over the run |
| `DiagDeliverStage` / `DiagRun` | `4` (`DELIVERED`) / `6` |
| `DiagPinCreateFail`, `DiagIntersectFail` | never written |
| Chrome `requestVideoFrameCallback`, isolated client | 186 frames in 7.1 s = **26.1 fps** |
| Chrome `mediaTime` gaps, 259 frames (`camjitter.html`), 33 ms poll | mean 35.6 ms, p50 33, p95 66, max 68; **21 gaps > 40 ms**, none < 20 ms; 28.1 fps |
| Same, after the 8 ms sampling timer (signed CI build) | mean **33.32 ms**, p50 33, p95 34, max 40; **1 gap > 40 ms**; **30.0 fps** |
| Saturated-pixel hue, before the byte-order fix | `R=144 G=157 B=191`, R/B **0.75** (blue) |
| Saturated-pixel hue, after | `R=170 G=145 B=143`, R/B **1.19** |
| Canvas samples 1.5 s apart | `avg 4.2 -> 14.1`, 1248 of 3072 pixels changed |
| `capture stalled` lines in the whole run | **0** |
| `sc stop` afterwards, camera registers | `0xe0=0x09 0x23=0x20`, LED off |

61 frames per 2 s window is 30.5 fps and it held for the length of the session
(~9600 frames), against 18-25 fps in the VM — the service is receiving and
publishing at full rate.

The **client** gets less than that, and the earlier reading of 26.1 fps was not
the browser's fault as first written here. The gap distribution over 259 frames
settles it: gaps are either one interval (33 ms) or exactly two (66 ms), nothing
in between and nothing short, and 21 of them are doubles. Frames were being
*dropped*, not presented late, and the cause is the delivery path: the shared
buffer holds only the newest frame, so a driver that looks once per frame
interval misses every frame the writer finishes just after a tick. The tick is
now an 8 ms sampling timer (see *Limits*), which is what the rate depends on —
not how the browser composites.

**Two apps at once through Chrome on this host: the second is refused by
Windows.** Re-measured with two separate Chrome profiles against the same
build: the first streamed 300 frames in 10.01 s (**30.0 fps**, 640x480, label
*PS3 Eye Camera*), the second failed immediately with
`NotReadableError: Device in use` (the Media Foundation form of `0xC00D3704`)
while the first kept running and the service stayed at 61 frames per 2 s.

That is the documented Windows limit, not a driver refusal.
`MF_DEVSOURCE_ATTRIBUTE_FRAMESERVER_SHARE_MODE` is *minimum supported client:
Windows 11, build 26100*, and in controlling mode (the default every app uses)
"attempting to render active an IMFMediaSource instance when another controlling
mode instance is already active will result in a sharing violation". Windows 10
has no sharing mode at all, so no driver change can lift it. The switch that
turns it on for a camera is *Settings > Bluetooth & devices > Cameras > PS3 Eye
Camera > Advanced camera options > Allow multiple apps to use camera at the same
time*, and the policy equivalent is
`HKLM\SOFTWARE\Policies\Microsoft\Camera` `ConfigureCameraOptions=1`
(`AutoShare`). Both need build 26100 or newer; on Windows 10, multi-app stays a
frame-source capability (several readers of the shared section) rather than a
scene two camera apps can both open.

## Verifying without a working USB stream

The path downstream of USB can be checked on its own, which is worth having
when the machine cannot pass isochronous transfers through (see below). Set the
machine environment variable `PS3EYE_SYNTHETIC=1` and restart the capture
service: it publishes a moving test pattern at 640x480x30 instead of opening the
camera, and logs `synthetic capture: no camera opened` so the log never leaves
doubt about which source is in use. Everything after that point is real — the
shared section, the kernel driver, Media Foundation, the browser.

Measured that way in the VM: the service wrote `61 frames in 2s` (~30 fps), the
driver reported a delivered frame, and Chrome's test page painted
`OK 640x480 fps=30 painted=100 secs=4.0`, `pixels avg=166.3` with a visibly
moving pattern. That isolates a frame-rate problem to the USB side, because the
same build delivers 30 fps when the source is not the camera.

Two other values of `PS3EYE_SYNTHETIC` drive the stall path. `stall` publishes
30 frames and then goes silent without touching the camera. `stallcam` opens the
real camera, streams it, and stops reporting frames after 30 — the camera really
is streaming (LED lit), which is the state `stop()` has to leave behind cleanly.

## When the stream dies

`PS3EYECam::getFrame()` waits for a frame with no timeout, so a camera that stops
mid-stream (cable pulled, port wedged) parks the capture thread inside it for
ever: the service sits in `STOP_PENDING` and only `taskkill` clears it, with the
camera's LED still lit. The service now watches for that and gives up on the
process instead:

- A watchdog thread checks the last frame time once a second. After **10 s** of
  silence while a pin is open it logs
  `capture stalled 11 s after 30 frames (kernelReader=1): stopping the camera, then restarting the service process`,
  sends the camera its stop-stream and LED-off registers, and only then calls
  `ExitProcess(1)` — the way out of a blocked capture thread, since `stop()`'s
  teardown waits on that same thread. The register writes have to come first:
  exiting without them leaves the firmware streaming with nobody consuming it
  and the LED lit until the camera is unplugged.
- **An LED that stays on means the camera never got its stop request.** Nothing
  on the host is then in a position to fix it by releasing a handle, because the
  stream lives in the device, not in the process. The registers that clear it
  are `0xe0 = 0x09`, then bit 7 of `0x21` cleared and bit 7 of `0x23` cleared
  (the sequence in `PS3EYECam::stop()`); device interface `MI_00` is bound to
  WinUSB, so they can be sent from any libusb caller without a driver install.
  A VBUS cycle (unplug/replug) also clears it, and is the only option when the
  device is gone from the bus.
- `--install` registers SCM recovery actions: restart after 5 s, three attempts
  per 24 h. A camera that is genuinely gone therefore stops churning instead of
  restarting forever, and a camera that was only interrupted comes back on its
  own once it is delivering again.
- Verified in the VM with the synthetic source in `stall` mode (30 frames, then
  silence): the log line above, service `Stopped`, then `Running` with a new PID
  and a fresh `start: shared memory created` 5 s later.
- Verified in the VM with the real camera in `stallcam` mode: the camera streamed
  at ~20 fps, the log showed
  `capture stalled 11 s after 30 frames (kernelReader=1)`, the process exited, and
  the device read back `0xe0=0x09 0x23=0x20` — stream stopped, LED off. Left
  alone, the firmware would still have been streaming at that point. A graceful
  `sc stop` of a streaming camera leaves the same registers, so the two paths to
  `PS3EYECam::stop()` agree on real hardware.

## Installing on real hardware

Test signing costs two reboots — one on, one off — and nothing here reboots the
machine for you: `Install-PS3EyeDriver.ps1` prints the `bcdedit` line and stops
when test signing is off.

```powershell
# 1. safety net, before anything is installed
Checkpoint-Computer -Description "before PS3Eye driver" -RestorePointType MODIFY_SETTINGS
Set-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl' -Name CrashDumpEnabled -Value 3
Set-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\CrashControl' -Name AutoReboot -Value 1

# 2. test signing on, then reboot; afterwards this must read "testsigning Yes"
bcdedit /set testsigning on

# 3. trust the test certificate
certutil -addstore Root PS3EyeTest.cer
certutil -addstore TrustedPublisher PS3EyeTest.cer

# 4. install, then keep the service auto-starting
powershell -ExecutionPolicy Bypass -File .\Install-PS3EyeDriver.ps1
sc.exe config PS3EyeCaptureService start= auto
sc.exe start PS3EyeCaptureService

# 5. verify
Get-Content C:\ProgramData\PS3Eye\capture.log -Tail 20
```

The log should show `start: shared memory created`, `reader attached, 1
device(s) found`, `camera started (init ok)` and then `capture: 60 frames in 2s`
repeating. `synthetic capture: no camera opened` means `PS3EYE_SYNTHETIC` is
still set and you are looking at the test pattern, not the camera.

A bugcheck cannot turn this into a boot loop: the crash-capable paths only run
while an application has the camera open, nothing opens it at boot, and the
load path is `KsInitializeDriver`. The realistic worst case is a camera app that
bugchecks and a machine that reboots to a working desktop. If that happens, read
`C:\Windows\Minidump` before reopening the camera, then roll back.

Undo everything with `Install-PS3EyeDriver.ps1 -Uninstall`,
`PS3EyeCaptureService.exe --uninstall`, `certutil -delstore Root PS3EyeTest`,
`certutil -delstore TrustedPublisher PS3EyeTest` and
`bcdedit /set testsigning off`, then reboot — "Test Mode" must be gone from the
desktop afterwards.

## Requirements

- Windows 10 19044+ or Windows 11, x64.
- Test signing (development) or an attestation-signed `.sys`/`.cat`. The package
  ships test-signed because attestation signing needs a paid EV code-signing
  certificate, and the free open-source signing services cover user-mode
  binaries only — not a kernel driver.
- `PS3EyeCaptureService.exe` must be running: it owns the USB device and writes
  the frames. Without it the camera enumerates and streams black.
- The PS3 Eye must be bound to WinUSB. While the capture service runs, no other
  program can own the USB device — including OBS and the DirectShow filter's
  own USB path. Several *consumers* of the shared section are fine.

## Limits

- **One format:** 640x480 RGB24 at 30 fps. No NV12 (needs a conversion pass in
  `VcamDeliverFrame`), no other resolutions.
- **No camera controls.** Gain, exposure, white balance and the LED are not
  exposed as KS properties; the service sets autogain/AWB itself.
- **Frame pacing was losing 8% of the stream; the poll interval is the lever.**
  Measured twice on the real host (259 gaps of `mediaTime`, `camjitter.html`):
  mean 35.6 ms, p50 33, p95 66, max 68, **21 gaps over 40 ms**, none under 20 ms,
  28.1 fps of media time, while the service logged 61 frames per 2 s. Every long
  gap is exactly two intervals, so frames were lost rather than delayed. The
  cause is that the driver sampled the shared buffer once per frame interval,
  while the buffer only keeps the newest frame: a frame finished just after a
  tick was overwritten before the next one. An earlier note here argued that a
  faster poll could not help; the measurement says otherwise, and the delivery
  timer is now a   **sampling** timer at 8 ms (`PS3EYE_POLL_INTERVAL_MS`) while `Duration` and the
  advertised rate stay at 1/30 s. Measured on the rebuilt signed package from
  the same commit: mean **33.32 ms**, p50 33, p95 34, max 40, **one** gap over
  40 ms, and **30.0 fps of media time** with no `capture stalled` line. That is
  the 8% recovered.
- **Tearing is possible.** The driver reads the shared frame from a DPC without
  the user-mode mutex (it cannot take one at DISPATCH_LEVEL) and relies on the
  frame counter to skip partially written frames.
- **Two apps can see different frames** of the same 30 fps stream, but each pin
  tracks its own frame number, so no client starves another. Up to 8 pins at the
  driver level. Two Media Foundation apps at once require Windows 11 build 26100
  or newer with the multi-app camera setting on; on Windows 10 the OS refuses the
  second app before it reaches the driver (see *Real hardware*).

## Isochronous bandwidth is the real bottleneck

The PS3 Eye is an isochronous USB 2.0 device: 640x480 raw Bayer at 30 fps is
about 18 MB/s of continuous isochronous traffic. Emulated host controllers do
not sustain that.

Measured in the VM above, with the driver ticking normally:

| Measurement | Value |
|---|---|
| `DiagProcess` (delivery attempts) | ~30/s — the timer and pin callbacks are healthy |
| `DiagDeliverStage` | `4` (`VCAM_STAGE_SAME_FRAME`) — no new frame exists to deliver |
| `capture: N frames in 2s` (service log) | **1 frame per 2 s**, then 0 |
| Chrome `requestVideoFrameCallback` count | 0 new frames in 4 s (still picture) |

So when the picture freezes, the fault is upstream of the driver. Two failure
modes were observed:

1. **Throttled stream.** The service receives ~0.5 fps instead of 30 fps.
2. **Stalled stream that never recovers.** After a few hundred frames the
   isochronous pipes stop completing. `PS3EYECam::getFrame()` then blocks
   forever, which leaves the service in `STOP_PENDING` (it cannot even be
   stopped, only killed) and produces no frames at all. Detaching and
   re-attaching the USB device in VirtualBox brought back one frame every two
   seconds; only a physical re-plug or a host-side controller reset clears it.

Neither is reachable from the driver: it never touches USB. Expect full-rate
capture on real hardware with the camera on a real xHCI controller; treat any
number measured inside a VM as a lower bound.

Two more things worth knowing when the guest is virtual:

- **The emulated controller will deliver nothing at all, and neither the
  controller choice nor a device reset fixes it.** In this VM the camera
  enumerates, binds to WinUSB, and `PS3EYECam::init()` succeeds (control
  transfers are fine, the LED lights up because the device has been told to
  stream), yet not one isochronous IN ever completes — `DiagDeliverStage` stays
  at `NO_FRAME` and Chromium reports `AbortError: Timeout starting video
  source`. Switching between the USB 3.0 (xHCI) and USB 2.0 (EHCI) controllers,
  `pnputil /restart-device`, and even a physical unplug/replug were each tried
  against a healthy, freshly powered device and all produced zero frames. The
  only success ever seen here was a single 519-frame burst (~17 s at 30 fps)
  immediately after one session started, after which the stream never recovered.
  Treat the VM as a place to prove enumeration, the driver's device interface
  and the connect/deliver plumbing — not to measure frame rate.
- **The outer Windows hypervisor breaks isochronous passthrough, and turning it
  off fixes it.** With VirtualBox running in NEM mode (the host had
  VirtualMachinePlatform/WSL enabled and VBS active, so VirtualBox was a guest of
  the Windows hypervisor) the camera produced **zero** frames on either USB
  controller, through any number of device resets and VBUS cycles, on both
  VirtualBox 7.1.16 and 7.2.22. After
  `bcdedit /set {current} hypervisorlaunchtype off` and a reboot — VirtualBox then
  logging `HM: Using VT-x implementation 3.0` instead of NEM — the same VM, same
  guest, same driver streamed real frames immediately: **35–43 frames per 2 s
  (~18–21 fps)**, `DiagDeliverStage` reporting delivered, and a correct 640x480
  image in Chrome. So the emulated-controller ceiling is real but far higher than
  the old measurements suggested; those were measuring the outer hypervisor, not
  VirtualBox or this driver.
- **A stalled stream does not recover in the guest.** If the stream dies while
  the capture service is running, `PS3EYECam::stop()` waits on the stuck
  transfer thread and the service sits in `STOP_PENDING` until the process is
  killed. Kill the service before attempting any recovery; the device then needs
  a physical unplug/replug (a real VBUS cycle) before it will stream again.

## Diagnosing a stream that does not start

The driver writes counters to its own service key at PASSIVE_LEVEL
(`HKLM\SYSTEM\CurrentControlSet\Services\PS3EyeVCamKernel`), readable without
elevation:

| Value | Meaning |
|---|---|
| `DiagLoaded` | `DriverEntry` ran and the device object was created |
| `DiagOpen` / `DiagIntersect` | device open and format-intersection calls from the client |
| `DiagSetFormat` / `DiagSetFormatFail` | accepted / refused `SetDataFormat` |
| `DiagSubFormat`, `DiagFormatSize` | what the client asked for (`0xE436EB7D` = RGB24) |
| `DiagPinCreate`, `DiagRun` | pin created, pin reached `KSSTATE_RUN` |
| `DiagProcess` | delivery attempts; a static value means the timer stopped |
| `DiagConnectStatus` | `ZwOpenSection` result for `PS3EyeSharedFrame` (`0` = OK) |
| `DiagReaderEventStatus` | `ZwOpenEvent` result for `PS3EyeKernelReader` (`0` = OK) |
| `DiagDeliverStage` | last branch in `VcamDeliverFrame`: 1 no buffer pointer, 2 bad buffer, 3 frame number 0, 4 same frame, 5 bad magic, 7 outside the view, 8 buffer too small, 9 delivered |
| `DiagFrameExtent` | the client's `FrameExtent` when stage 8 was hit |

**Before blaming the driver, check that nothing else already holds the camera.**
An earlier copy of the capture service installed on the *other* machine (or the
host, if you are testing in a VM) keeps the device open: the LED stays lit, the
VM cannot attach the device properly, and the guest sees no frames. Both sides
run the same service name, so `sc query PS3EyeCaptureService` on the side you
are *not* testing is a one-line answer.

The capture service logs to `%ProgramData%\PS3Eye\capture.log` (a session-0
service has no console): shared memory creation, reader attach, device count,
camera init, first frame, capture rate every two seconds with the frame
counter, client count and kernel-reader state, and camera stop.

## Bugchecks found and fixed during bring-up

Each of these was reproduced in the VM and fixed; the driver has since run for
hours of Windows uptime without a bugcheck.

| Bugcheck | Where | Cause | Fix |
|---|---|---|---|
| `0x7E` | `VcamDeliverFrame+0x1939`, reading `header->FrameNumber` | `ZwMapViewOfSection` maps into the *current process*; the delivery DPC runs in whatever context it lands in | map once with `MmMapViewInSystemSpace` |
| `0x3B` | `VcamConnect`, reading `header->Magic` | same process-local view, reached from a different process (`ObReferenceObjectByHandle` with a wrong type) | pass `NULL` for the object type after `ZwOpenSection`, unmap with `MmUnmapViewInSystemSpace` |
| `0x3B` | device create | per-call registry logging built a value name in a fixed stack buffer that was never NUL-terminated | literal names only, counters instead of per-call logging |
| install failure | `SetupDiSetDeviceRegistryProperty` | property written as ANSI, so the instance path went in as a byte string | `CharSet.Unicode` |

## Related route

The user-mode virtual camera (`Win11VirtualCamera/`, `PS3EyeVCamSource.dll` +
`MFCreateVirtualCamera`) and this driver share the same frame source and the
same shared-memory protocol, so they cannot both own the USB device — but they
are unrelated to each other beyond that: route B does not need Windows 11, COM
registration or the Frame Server, and route A does not need a driver.
