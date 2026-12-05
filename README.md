# PS3EyeDirectShow
Windows DirectShow source filter for the PS3 Eye Camera via WinUSB (32 / 64 bit)

This package is an extension of [https://github.com/inspirit/PS3EYEDriver/](https://github.com/inspirit/PS3EYEDriver/), which is itself a port of the PS3 Eye Linux driver to Windows. This project wraps that code into a DirectShow source filter so that it behaves like a USB camera with a native Windows driver. Any application that goes through the standard DirectShow API to connect to a webcam should (in theory) be able to use this driver. This code has only had limited testing so there may be compatibility issues with some apps.

## What it solves

- **A PS3 Eye that Windows lists as a camera.** Chrome, Edge, Brave, Firefox,
  Teams and the Camera app find it by name, with no filter flag, no OBS and no
  bridge program in front of the browser.
- **One capture path for every app.** One service owns the USB device and
  publishes the newest frame; apps read that frame instead of each trying to
  open the camera. The USB side is single-client, so this is what lets 32- and
  64-bit DirectShow and Media Foundation clients, and several apps at once, use
  the same camera.
- **Several apps at once, where Windows allows it.** Every reader tracks its own
  frame number, so a second app neither starves nor slows the first: 29.1 fps
  each with two readers, 30 fps in a browser. Windows 11 build 26100 and newer
  needs its multi-app camera setting turned on; below that Windows gives a
  camera to one app at a time and the second one gets
  `NotReadableError: Device in use`. That refusal is the OS camera pipeline, not
  this driver.
- **The camera is off when nobody is watching.** Capture starts when the first
  app opens the camera and stops when the last one closes it, so the LED is not
  lit around the clock.
- **No USB code in kernel mode.** The service that talks to the camera and
  decodes the frames is a user-mode process, so a USB or capture fault takes
  down the service instead of the machine. The optional AVStream driver only
  copies frames out of the shared buffer.

## User Space WinUSB Based Driver
This project makes use of the generic WinUSB driver to communicate with the camera. This has several advantages and disadvantages compared to a native camera driver. The biggest advantage is all of the code runs in user space instead of kernel space. This means any flaws in this driver will only affect the program that's using the camera instead of crashing the entire operating system. The part that runs in kernel space is the WinUSB driver and it's a stable component provided by Microsoft. It provides a generic way for user space programs to communicate with the device.

Another big advantage of a user space driver is it's much easier to directly make use of other libraries such as libusb and the github project that this driver is based on.

On the other hand native camera drivers have slightly better performance. Also Windows will automatically make those cameras available via the DirectShow API (both 32 and 64 bit) as well as Windows Media Foundation. There isn't any need to provide a custom DirectShow or WMF source for a native camera.

## Native camera instead of a DirectShow filter
A DirectShow filter only helps apps that speak DirectShow (or go through a wrapper for it). If you want Windows itself to expose the PS3 Eye as an ordinary camera — so the browser, Teams and the Camera app list it without any flag — `Win11VirtualCamera/` holds two routes that do that on top of the same WinUSB capture code:

- **`Win11VirtualCamera/`** — a Media Foundation virtual camera installed by a user-mode installer (Windows 11 22000+).
- **`Win11VirtualCamera/KernelDriver/`** — a root-enumerated AVStream camera driver: a real device node that works on Windows 10 as well.

Both routes share one capture service that owns the USB device, so several apps can read the same frames at once. `Win11VirtualCamera/KernelDriver/COMPATIBILITY.md` records what was verified, the measurements behind it, and the one caveat that matters: the PS3 Eye's isochronous stream needs a real USB controller to reach 30 fps, and a virtual machine does not give it one.

Neither route is installed by the DirectShow installer above; they have their own installers in their folders.

## 32 / 64 bit
This project provides both a 32 bit and 64 bit source filter. Every application that uses a DirectShow camera must load its source filter library (usually a wrapper to a native camera provided by Microsoft). 32 bit applications require 32 bit libraries, and 64 bit applications require 64 bit libraries. Thus if the source filter is only provided as a 32 bit library the camera can only be used by 32 bit applications.

There's another PS3 Eye driver by [Code Laboratories](https://codelaboratories.com/) that seems to take a similar approach to this driver in that it provides a custom DirectShow source filter instead of using the default wrapper. That driver is more mature and well tested than this one, but it only provides a 32 bit source filter and won't work with 64 bit apps.

Some examples of 64 bit DirectShow applications:
- [ViewTracker](https://store.steampowered.com/app/929270/ViewTracker/)
- [OBS Studio](https://obsproject.com/)
- [VLC media player](https://www.videolan.org/vlc/)

## Installing

There are three installers, and they are independent.

**DirectShow filter (upstream build).** The easiest way to get started with this driver is to head to the [upstream releases section](https://github.com/jkevin/PS3EyeDirectShow/releases) and download the installer. It will install the DirectShow filters as well as a generic WinUSB driver. If it detects that the Code Laboratories driver is already installed it will only install a 64 bit DirectShow filter. The driver component provided by Code Laboratories is WinUSB compatible so there isn't any need to install another one.

**Native camera (`Win11VirtualCamera/`).** Published on [this fork's releases](https://github.com/ruletz/PS3EyeDirectShow/releases). Extract the zip and run one script from the extracted folder:

```cmd
bcdedit /set testsigning on
:: reboot, then:
powershell -ExecutionPolicy Bypass -File .\Setup-PS3Eye.ps1
```

That package is **test-signed**, which is why the first step exists; a properly signed driver skips it. It is not signed with a real certificate because that costs money: a kernel driver needs Microsoft attestation signing, which needs an EV code-signing certificate, and the free open-source signing services cover user-mode binaries only. `Setup-PS3Eye.ps1` trusts the test certificate, creates the camera device, installs the capture service and tells you how to let several apps share the camera on your Windows build. `-Uninstall` reverses it. It installs a root-enumerated camera device, so Windows and every browser list the PS3 Eye without any filter or flag. `Win11VirtualCamera/KernelDriver/COMPATIBILITY.md` records what was measured on real hardware before it was published.

**DirectShow filter, user mode (`MediaFoundationSource/`).** The route to pick when the machine has to keep test signing off — for example because an anti-cheat driver will not load while it is on. Nothing here is a kernel driver, so the package needs no signing, no `bcdedit`, no reboot and no Secure Boot change, and it works on Windows 10 as well as Windows 11. Build `MediaFoundationSource/PS3EyeVirtualFilter.vcxproj` (x64, Release) and `PS3EyeCaptureService.vcxproj`. Both use whichever Visual Studio is installed and put their output in `MediaFoundationSource\bin\x64\Release\`. From an elevated prompt:

```cmd
mkdir "C:\Program Files\PS3 Eye"
copy MediaFoundationSource\bin\x64\Release\PS3EyeVirtualCam64.dll "C:\Program Files\PS3 Eye\"
copy MediaFoundationSource\bin\x64\Release\PS3EyeCaptureService.exe MediaFoundationSource\bin\x64\Release\libusb-1.0.dll "C:\Program Files\PS3 Eye\"
"C:\Program Files\PS3 Eye\PS3EyeCaptureService.exe" --install
regsvr32 /s "C:\Program Files\PS3 Eye\PS3EyeVirtualCam64.dll"
```

The service owns the USB device and publishes the newest frame in shared memory; the filter is a thin DirectShow source that hands those frames to whichever app opens it, which is what lets several apps read the same camera. It appears to DirectShow apps as **PS3 Eye Virtual Camera**. Verified on Windows 10 with a real camera: `ffmpeg -f dshow -i "video=PS3 Eye Virtual Camera"` streams 640x480 RGB24 at about 27-30 fps, and Chrome/Brave `getUserMedia` returns the same stream at 640x480 30 fps. The camera turns off (LED dark) when the last app closes it. `PS3EyeCaptureService.exe --uninstall` plus `regsvr32 /u` reverses the install.

## Compiling From Source

Requirements:
- Visual Studio 2017
- Windows 10 SDK
- WIX

First clone the repo and init the submodules:
```
$ git clone https://github.com/jkevin/PS3EyeDirectShow.git
$ cd PS3EyeDirectShow
$ git submodule init
$ git submodule update
```

Open `libusb/msvc/libusb_2017.sln` in Visual Studio 2017. If you don't have the Windows 8.1 SDK, change the SDK target to Windows 10 in all of the libusb project properties. Build the solution with all desired configurations. Next open PS3EyeDriverMSVC.sln and build the desired configs again.

If you would like to make the compiled DirectShow filters available to other applications, run `c:\windows\system32\regsvr32.exe <path to filter dll>` from an administrator command prompt. If you have run the installer make sure to uninstall the package before doing this. Use `c:\windows\system32\regsvr32.exe /u <path to filter dll>` to unregister the filter.

If the DLL was built with a debug configuration it's possible to use WinDBG to set a breakpoint in the filter code which will be hit when using the camera with any DirectShow application.

To build the installer, first build the 32 and 64 bit release configurations of the solution. Then right click on the PS3EyeInstaller project in the solution explorer and click build.

## TODO
- Manual exposure and white balance controls
- Windows Media Foundation source?
