# Changelog

## CSW 0.1.0 (ChromaOS Subsystem for Windows)

**First public ChromaOS ARM64 Linux release** (ported and extended from upstream PocketNT 0.2.0, GPL-3.0).

- **Native Linux ARM64 port (`csw-kernel`)**: static-PIE `aarch64-linux-musl` build mapped above Windows' 128 TB user VA (`~0xaaaa...`), running natively on ChromaOS (Fedora 45 ARM64 / Linux 7.4) with zero VM overhead.
- **ChromaOS desktop integration (`chromaos/`)**:
  - `csw-display`: Qt6 Wayland / KDE Plasma 6 frontend with touch gestures, clipboard sync, virtual keyboard (IME) support, and `Ctrl+Alt+P` seamless single-window pop-out.
  - `csw-sound`: native PipeWire / PulseAudio audio daemon (`dlopen`, zero build-time audio header deps).
  - `csw` CLI & `csw_manager.py` graphical manager + `.desktop` launcher.
- **Adreno 830 / ChromaVK GPU 0 & live Task Manager telemetry**:
  - Upgraded WDDM model to 2.4 (`2400`), implemented `NtDxgkIsFeatureEnabled(0x10000000)`, `NtGdiDdDDIQueryStatistics` (`Type 0/5/10/11/12/13/14`), `KMTQAITYPE_GETNODEMETADATA`, `KMTQAITYPE_NODEPERFDATA` (Adreno devfreq), and `KMTQAITYPE_ADAPTERPERFDATA` (Adreno `gpuss0-thermal` live temperature).
  - Implemented all 5 GPU PCW counter sets (`GPU Engine`, `GPU Adapter Memory`, `GPU Local Adapter Memory`, `GPU Non Local Adapter Memory`, `GPU Process Memory`), fixed 64-bit `CounterMask` offset in `pcw.cpp`, and auto-linked `dxgmms2.sys` MUI metadata.
  - Task Manager Performance tab now natively displays `GPU 0 (Qualcomm(R) Adreno(TM) 830 GPU)`, 3D/Copy/Video Encode/Video Decode graphs, dedicated/shared VRAM, driver version/date, and live temperature.
- **Configuration Manager PnP device tree (`\Device\DeviceApi\CMApi`)**:
  - Added kernel-mode PnP device enumeration, `SetupDi` interface & `DEVPKEY_Gpu_*` properties, and Simplified Chinese (`LCID 0x804`) Device Manager class localization.
- **ChromaOS system identity**: hostname `ChromaOS`, `ChromaOS Network Interface`, and `Qualcomm(R) Snapdragon(TM) 8 Elite (Oryon)` processor brand string.

---

## Upstream PocketNT 0.2.0

**Programs for Intel and AMD processors (x64) run.**

Until now PocketNT ran ARM64 programs only. Windows 11 for Arm brings a translator for x64 programs, Prism, and PocketNT can
run it now. It is part of the Windows you have already installed: update the app, and start an x64 program like any other.

- **Tried so far**: LibreOffice, Audacity 4, Obsidian, qBittorrent, XnView MP, RetroArch, ScummVM, Chocolate Doom, MPC-HC, FFmpeg, 7-Zip,
  Notepad++, PuTTY, Node.js, Python, Git, and PowerShell 7 with .NET, all in their x64 versions. 7-Zip's benchmark reaches 80 % of
  what its ARM64 version does on the same phone.
- **Direct3D 11 on the phone's GPU, and sound**, work for x64 programs too.
- **Windows' own DLLs stay ARM64 code** in these programs. Only the program's own code is translated.
- An ARM64 program can start an x64 one, and the other way round.
- Where a program has an ARM64 version, that is still the better one: it starts faster.

**Not supported: 32-bit programs (x86).** Many 64-bit programs come in a 32-bit installer. PocketNT says so now when you start one;
take the ZIP, portable or MSI download then.

**More programs**

Ten more ARM64 programs were tried: Everything, KeePassXC, DB Browser for SQLite, gVim, mpv, OpenTTD, DOSBox-X, Godot, PicView and Zen.
[The list](docs/programs.md) says what to get and what does not work. What they and the x64 ones needed helps others too:

- **LibreOffice is tested in depth**, for ARM64 and x64: texts, sheets with formulas and charts, slides and drawings, saved as
  OpenDocument, Microsoft Office and PDF files and read again.
- **The right keys in games**: programs get the true scan codes of keys, and menus show the keys' names.
- Programs that bring their own fonts see them. Chinese text is no longer hair-thin in some programs.
- Programs that draw text from its outlines get them.
- What a program for the console prints is seen when another program started it.
- Videos and pictures with more than 8 bits per color are shown.
- Programs that cannot be moved in memory start.
- Batch files (.cmd, .bat) open from the desktop, and from programs.
- **The screen no longer freezes when a window is closed, minimized or scrolled** at the moment a timer runs out, as in Task Manager ([#105](https://github.com/everettjf/PocketNT/issues/105)).
- File Explorer opens also when it is the first thing you open, right after Windows has started.
- **From the phone**, by [@villager1314](https://github.com/villager1314): the same text can be copied again after Android has cleared its
  clipboard; programs learn at once when the battery's state changes, and which processors are the fast ones; sound plays also on phones that
  refuse the fast path; and correcting a word while it is being composed no longer drops the rest of it.
- The desktop no longer restarts when a program tells all windows of a changed setting, as LibreOffice does at its start.
- Programs with WPF windows no longer end with an error now and then when they are closed.
- Programs learn that Windows' H.264 decoder is not available, instead of trying it in vain. Those with a decoder of their own use that.

This is new, and we have one phone, a Pixel 10 Pro: if you have another, please
[tell us](https://github.com/everettjf/PocketNT/issues/new/choose) which programs and games work and which do not.

## 0.1.9

Files open, and Windows is more stable.

**Files, pictures and videos**, by [@Alihkhawaher](https://github.com/Alihkhawaher)

- **Files open**: a double tap on a video, a song, a picture, a page or a PDF opens it, in VLC, Chrome, Notepad++ or what else is
  installed, and in an Android app when nothing here can. Before, videos gave an error and a picture was sent to a printer that is
  not there. Web addresses open in Edge.
- **A picture viewer**: the folder's pictures one after another, by swiping, with the arrows or the keys; a double tap enlarges.
- **Open with** works, and can remember the program for a type.
- **The screen stays on while a video plays**, as long as PocketNT is in front. *Keep the screen on* in the menu does the same for
  as long as you like.
- **The menu is easier to find**: a button in the taskbar opens it, and the handle at the left edge is larger.
- *Set as desktop background* and *Personalize* change the picture of the desktop.
- What a program registers for the user only, such as file types, is seen. When the desktop's process ends, it comes back by itself.
- The phone's keyboard comes in Start only when its search box is tapped. It covered the menu of the power button.

**Display**, by [@delusional-png](https://github.com/delusional-png)

- **Display** in the menu sets how large Windows shows everything, from 100 to 350 %.
- The picture is sharp where a pixel of Windows is a pixel of the phone, and scrolling follows the finger in finer steps.

**Fixed**

- **A cause of Edge and other large programs closing at random is gone.** When several of their threads started at the same moment,
  they could break a table that all programs share.
- **"The remote procedure call failed" (0x800706BF).** Windows' central service, RPCSS, could crash when a program ended in the
  middle of a call, and everything that needs it failed from then on. A program that was ended could also stop all of Windows.
- **Programs for Intel and AMD processors get a clear message**, instead of "not a valid application". Many installers that have ARM64 in
  their name are such programs themselves; the message says what to do then.
- **Japanese text is no longer boxes**, by [@motookofuji-beep](https://github.com/motookofuji-beep): fonts are found whatever the case of
  their file's name.
- Programs that read performance counters get values, where they crashed or saw nothing. Task Manager shows the processors' speed and
  all processes; its use of the CPU in percent still stays at 0.
- Reading what processes use costs less, by [@BaranBey1331](https://github.com/BaranBey1331).

## 0.1.8

Windows stays open.

**Fixed**

- **Android ends Windows less often.** Android allows all apps together 32 processes of the kind PocketNT uses and ends the oldest
  when there are more, which was Windows itself, often soon after Edge was opened and with plenty of free memory. Windows'
  services share processes now: with Edge open there are 24 where there were 36. Many programs or tabs at once can still
  reach the limit; the message then says what helps.
- **The blue box without text has its text**: Windows' own message "This app can't run on your PC", which comes for
  programs that are not for ARM64. Text that other programs draw in the same way appears too.
- Choosing a file from the trash as the Windows image no longer crashes the app.

**What programs are told**, by [@BaranBey1331](https://github.com/BaranBey1331)

- Sockets have timeouts, linger and error codes as on Windows; jobs know the processor time and the data their
  processes used; more questions about processes, threads, memory and window classes have answers.
- Reports count a missing system call once, however often it was called, so more of the log's important lines fit.

## 0.1.7

- **Windows keeps the user's own folder**, by [@Alihkhawaher](https://github.com/Alihkhawaher). After a program such as Edge had loaded
  the profile, Windows went on with a temporary one: File Explorer said that `C:\Users\TEMP\Desktop` is unavailable, and what
  programs saved could be lost. A Windows that has it is put right at its next start, with what programs have saved in the temporary
  folders.
- **Smoother windows**, by [@BaranBey1331](https://github.com/BaranBey1331): transparent windows are put together about three times as
  fast, and the time that takes counts towards the next picture instead of delaying it.

## 0.1.6

- **The log is a file now**: *Help and feedback* → *Report a problem* saves it in `Download/PocketNT`, to attach to an issue or to share.
  It has the whole logs of the last three starts of Windows with the time of each line, so a crash is still in it after Windows
  was started again.
- For developers: GitHub installs Windows and runs the guest tests for every pull request.

## 0.1.5

More phones reach the desktop, and what users of PocketNT wrote for it.

**Fixed**

- **The desktop appears on phones with older processors**, such as the Snapdragon 680 (SM6225): ARMv8.0, with Cortex-A53, A57,
  A72 or A73. Windows 11 uses instructions that came with ARMv8.1, and they stopped it without a word. PocketNT does their
  work there now, which is slower than on newer phones. We have no such phone: it was tried on a Pixel that does without
  them.
- **When the phone's storage was full once**, Windows forgot every later change to its registry, also after there was space
  again: settings and installed programs did not stay. That no longer happens, and a registry that has it already is mended
  at the next start.

**Google Chrome and video**, by [@Alihkhawaher](https://github.com/Alihkhawaher)

- Google Chrome starts maximized, and on processors before ARMv8.3 JavaScript no longer crashes. Without a GPU it drew one
  picture in two seconds; now a composed frame gives its place in the queue back.
- Video is smoother: programs find the display through DXGI and are told when its next picture begins, and windows are put
  together beside the program that draws.
- VLC shows its picture as it comes: the GPU driver speaks Direct3D 11.1 and has the video interface, which video players ask
  for. It decodes no video yet, so they do that on the processor. VLC's window opens to the size of the video.
- The taskbar goes away while a program fills the whole screen, as a video in full screen does.
- Programs made with Qt, VLC among them, no longer show half-size letters with wide gaps.
- Programs read the performance counter from the processor, without a system call.
- The keyboard has more time to come by itself after a tap on a text field, for slower phones.
- The services for printing and for finding devices on the network start. Windows' printers are not there yet.

**Touch**, by [@delusional-png](https://github.com/delusional-png)

- Three and four fingers do what they do on a Windows touchpad: all windows, the desktop, the next window, a window to one side
  ([list](docs/use.md)). Android's own gestures with three fingers have to be off for that.

**For programs and reports**, by [@BaranBey1331](https://github.com/BaranBey1331)

- Threads keep their names, and more of what .NET, Electron and tools for measuring ask Windows and the processor is answered.
- A report keeps the lines about errors from the middle of a long log.

## 0.1.4

The GPU of more phones. Until now Direct3D 11 was drawn by the GPU only on phones with a PowerVR like the Pixel 10's; on others the
processor drew everything.

- **Adreno** (Snapdragon), by [@yuzi0915](https://github.com/yuzi0915), who tried it on an Adreno 840.
- **Xclipse** (Exynos 2200 and later). [@BaranBey1331](https://github.com/BaranBey1331) and
  [@zmxnpquryet-gif](https://github.com/zmxnpquryet-gif) found out what these drivers need, on an Xclipse 940.
- **Mali**, on new phones and old ones.
- **Phones whose driver has only Vulkan 1.1**, by [@Alihkhawaher](https://github.com/Alihkhawaher), who tried it on a Mali-G76.
- Text is sharp on these phones too, since Windows draws at the DPI of the screen where the GPU can be used.
- If pictures are wrong with the GPU: *Help and feedback* → *Pictures wrong? Draw without the GPU*. Please also report it there.

We have none of these phones. What they need was tried on a Pixel that does without the same things, where all 41 test
scenes look as they should; whether each phone's own driver does its part, only its users can tell. The app checks the
GPU before it uses it, and the processor still draws where the check fails.

## 0.1.3

The current Windows, more programs, sharp text, and less waiting.

**Programs**

- **[A list of programs that work](docs/programs.md)**, with where to get each and how to install it. 19 of them are started or used
  with every version from now on. New are Firefox, Visual Studio Code, LibreOffice, Paint.NET, HandBrake, VLC, SumatraPDF,
  WinMerge, Git, Node.js with npm, Python, PowerShell 7, Neovim, Edit and ImageMagick.
- What they needed:
  - programs that other programs start are told Windows 10 as well, and what their manifests say of Windows versions they know;
  - programs that bring a newer copy of Windows' core messaging library, such as Firefox, start;
  - installers that ask the registry for the processor find `ARM64`, and choose the right files;
  - a program can open another that has just ended, as Git does;
  - sockets sort addresses and say which there are, so that Windows' own HTTP and certificate checks work;
  - window stations and desktops of a program's own;
  - Windows' colour profiles are installed. A Windows that is there already gets them with *Install Windows again*; without them,
    Paint.NET does not start;
  - files can have a second name (hard links); Android does not let apps make them, so there it is a copy.
- Installers take less time in folders with thousands of files.

**Windows**

- **Windows 11 26H2** (build 26300.10251) is what the app installs now, in English or Simplified Chinese. 24H2 is no longer offered
  or tested. One that is installed goes on working, and *Install Windows again* replaces it with 26H2: files in Documents, on the
  desktop and in the other folders of the user stay, programs have to be installed again. If the file of 24H2 is still in
  Download/PocketNT, you can delete it.
- Programs are told the version of the Windows that is installed.

**On the phone**

- **Sharp text.** Windows draws at the DPI of the phone's screen, in the steps it has itself (175 % on a Pixel 10 Pro), and a
  pixel of its is one of the screen. Before, the app enlarged a picture of 96 DPI. Programs that do not
  know about DPI draw at it as well, as far as Windows does it for them; their own pictures and distances stay small.
  Without a GPU that fits, everything stays at 96 DPI, as the processor has to draw every pixel.
- **The keyboard comes by itself in Edge** and other programs that draw their own caret: PocketNT looks for it in the picture
  after a tap. It goes again when the caret does.
- **PowerShell starts in 2 seconds** on a Pixel 10 Pro instead of 9, and other .NET programs start faster too. Windows has the
  libraries of .NET compiled for the phone's processor once after its setup; PocketNT now lets it do that. It
  happens in the background, behind everything else, some minutes after the desktop first came, and takes 220 MB.
- **Less power** while nothing happens, and much less while the desktop is not on the screen.
- **Edge ends when its last window closes**, instead of leaving some forty processes in memory.
- Programs that ask to run behind the others (idle and below normal priority) do.

**Fixed**

- On **Android 12** the app closed by itself when Windows was to start. The build now checks that the app calls
  nothing that Android 12 does not have.
- On phones with **Linux 4.14 to 4.16** (many with Android 12) no program could start, with `status 0xc0000145,
  parameters ffffffffc0000017` in PocketNT's log.
- The app could close by itself when a finger was already down as the desktop appeared (reported on a Xiaomi 14).
- A program, or all of them, could stop for good when a process ended at the wrong moment. A lock that processes share was taken
  and its holder noted in two steps; whoever was killed in between left it locked by nobody.
- A program could now and then hang, and hold up all others, when two of its threads closed the same shared object.
- When a program closed a pipe or socket that it was still reading from, the end of that request could be written into memory
  that was in use for something else by then.
- Programs with a current .NET crashed now and then while it cleaned up memory.
- A program that shows an animation through DirectComposition could stop for good.
- Edge's window could have black sides, and translucent windows had a yellow tint.

**Tests**

- They can run as on a phone with an older Linux (`OLD_LINUX=1 scripts/test_device.sh`), run a program at 200 %, tap into a field
  whose caret the program draws, and see a crash of the program itself.
- Installed and tested on a third Android: version 12, in an emulator.

## 0.1.2

For those who could not install it, and so that what works stays that way.

- **Android 11 and older** said "There was a problem parsing the package" and no more. Now the app can be installed there, and
  says that it needs Android 12. Windows still needs Android 12 or later.
- Installed and tested on a second Android: version 15, in an emulator, without a GPU that PocketNT can use. Windows installs
  and starts, and Edge runs, drawn by the processor.
- The tests now watch the app itself: starting Windows, programs in windows of their own, whether Edge stays open, starting
  without the GPU, and starting again after Windows was killed. Faults of the kernel in any program make them fail.
- The report says more clearly why a GPU does not fit.

## 0.1.1

For other phones than the one PocketNT was made on: it says what is wrong, and helps to report it.

- **A GPU that does not fit is no obstacle.** The app tries the phone's GPU before Windows starts. If the driver lacks something,
  crashes or hangs, the processor draws instead, and the app says so once. The desktop and ordinary programs work as before;
  programs that use Direct3D are slower.
- **A report about the phone.** *Report a problem* shows what a report says: phone, GPU, how Windows started and ended, and the
  log, without the names of your files. It goes nowhere until you copy or share it.
- **Reasons instead of a blank screen.** When Windows does not start, stops, or takes very long, the app says why as far as it
  knows. A phone with 16 KB memory pages, on which Windows cannot run, is told before the download.
- **New versions.** Once a day the app asks GitHub whether there is one, and leads to the download. This can be turned off in
  *Help and feedback*.
- The taskbar and the desktop keep clear of the screen's round corners.
- The start animation is half as big and stays until the taskbar is there. The setup is blue.
- Fixed: Microsoft Edge could close by itself a few seconds after it started, and was missing from Start.
- Fixed: the desktop stayed black after going back from *Install Windows again*.

## 0.1.0

The first public version.

- **Windows programs on Android, natively.** A user-mode NT kernel runs unmodified ARM64 programs and Microsoft's own DLLs in
  ordinary Android processes: no virtual machine, no translation, no JIT.
- **Setup on the phone.** The app downloads Windows 11 Pro 24H2 for Arm from Microsoft, in English or Simplified Chinese, checks
  it and installs it. Interrupted downloads go on where they stopped. Windows can be installed again without losing your files.
- **A desktop.** Explorer's icons and folder windows, with PocketNT's own Start menu, taskbar, window switcher and
  notifications.
- **Programs.** Notepad, Registry Editor, Task Manager, 7-Zip, Notepad++, PuTTY, Microsoft Edge, PowerShell, .NET Framework
  programs, MSI packages.
- **Graphics and sound.** Direct3D 11 on the phone's GPU through Vulkan; Direct2D, DirectWrite, Direct3D 9 and 12; sound in and
  out.
- **Made for a phone.** Touch, the on-screen keyboard, programs as Android windows of their own, the phone's files as drive D:.
- The app is in English and Simplified Chinese. Its help menu leads to Discord, Telegram and the list of issues.

[Known limits](docs/roadmap.md#known-limits)
