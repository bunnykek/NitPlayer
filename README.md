<h1 align="center">
  <img src="modules/gui/qt/pixmaps/misc/logo.svg" width="560" alt="NitPlayer">
</h1>

A free and open source media player for Windows that plays **Dolby Vision** and
**Dolby Atmos**. It is a fork of [VLC media player](https://www.videolan.org/vlc/),
based on the development version of VLC 4, and plays everything that VLC plays.

**[Download](#download)** | **[Features](#features)** | **[Settings](#settings)** | **[Known limits](#known-limits)** |
**[Requirements](#requirements)** | **[Building](#building)** | **[Full feature list](FEATURES.md)**

![The player with a paused Dolby Vision film, the Dolby Vision logo in the corner and the text "Dolby Vision | Dolby Atmos" above the seek bar](doc/images/player.png)

![Another scene of the film, with the same logo and text](doc/images/player-2.png)

<sub>The Dolby Vision logo is only shown for a moment. It comes from the Dolby extension
of Windows, and is not part of the player. The film belongs to its owners, and is not
included.</sub>

> [!NOTE]
> This is an independent project. It is not affiliated with or endorsed by VideoLAN
> or Dolby Laboratories, and it contains no Dolby software.

## Download

Get it from the [releases](https://github.com/bunnykek/NitPlayer/releases):

- **Installer** (`NitPlayer-...-setup.exe`): installs for your user, without administrator
  rights. VLC can stay installed, and the programs that open your files do not change.
- **Portable** (`NitPlayer-...-portable.zip`): extract it anywhere, such as on a USB stick,
  and start `NitPlayer.exe`. The settings stay in its folder.

The files are not signed, so Windows may say that it protected your PC. Click
*More info > Run anyway* if you got them from this page.

## Features

These are the additions to VLC. [FEATURES.md](FEATURES.md) describes them in detail.

| | VLC 4 (development version) | NitPlayer |
|---|---|---|
| **Dolby Vision on Windows** | Ignored, wrong colors with profile 5 | Played, on HDR and SDR displays |
| **Dolby Atmos on speakers and headphones** | Mixed down to 5.1 | Objects played at their own positions |
| **Dolby Atmos over HDMI** | Sent as plain Dolby Digital Plus | Announced as Atmos to the receiver |
| **What is being played** | In a separate window | In the control bar, at a glance |
| **120 fps video** | Many dropped pictures | Far fewer dropped pictures |

### Picture

- **Dolby Vision** profiles 5, 7, 8.1 and 8.4 (HEVC) and 10 (AV1), also in files that do
  not announce it.
- **Two Dolby Vision engines**:
  - **Dolby extension**: the one that Windows' own player uses, if it is installed on
    your computer (*Dolby Vision Extensions* in the Microsoft Store). It handles
    profiles 5 and 8.
  - **libplacebo**: open source and included. It needs nothing else.
- **HDR or SDR output**: follows the display, also when HDR is turned on or off during
  playback, or uses what you choose.
- **Smooth 120 fps video**: pictures are shown on time instead of being dropped.

### Sound

- **Dolby Atmos on speakers and headphones**: where the spatial sound of Windows is set
  to Dolby Atmos, the objects of Dolby Digital Plus tracks are played at their own
  positions, height included.
- **Dolby Atmos over HDMI**: Dolby Digital Plus with Atmos is announced as such to the
  receiver or soundbar, and high bit rate TrueHD is sent correctly.
- **Fixes**: no more crackling surround sound, and no more silence when the speed of
  Dolby or DTS audio is changed.

### Controls

- **Format in the control bar**: it shows what is really played, such as
  `Dolby Vision | Dolby Atmos`, or `Dolby Vision → SDR` while HDR is off. Point at it
  for details.

  <img src="doc/images/control-bar.png" width="560" alt="Control bar with the text Dolby Vision | Dolby Atmos, and the details above it: Dolby Vision profile 8 processed by the Dolby extension and shown in HDR, Dolby Digital Plus 5.1 with Dolby Atmos whose objects are placed by Windows">

- **Codec information** (*Tools > Codec Information*, or Ctrl+J): tells how the picture and
  sound are played, and what the file contains.

  <img src="doc/images/codec-information.png" width="560" alt="Codec information window, with what is playing now above the details of the video stream">

- **Choices in the menus and preferences**, which apply during playback.
- **Accent color**: purple, or one of seven other colors, or the one of Windows. Choose it
  in *Preferences > Interface*.

## Settings

| Setting | Menu | Choices |
|---|---|---|
| Dolby Vision | Video | Auto, Dolby extension, libplacebo, Off |
| HDR output | Video | Auto, Always HDR, Always SDR, Generate HDR from SDR |
| Dolby and DTS audio | Audio | Auto, Send to the device (Atmos), Send to the device (AC-3 and DTS only), Decode without Dolby Atmos |

*Auto* uses Dolby's extension when it can play the video, and libplacebo otherwise.

## Known limits

- Atmos over HDMI has not been confirmed on a real receiver yet. Reports are welcome.
- Atmos on speakers and headphones needs *Dolby Atmos* as the spatial sound of the device
  in the settings of Windows, and the Dolby Digital Plus decoder of Windows, which some
  computers lack. Otherwise, the sound is decoded to 5.1. See
  [what you need](#what-you-need-for-dolby-vision-and-atmos).
- Bluetooth headphones can stay silent in every program when Windows uses Dolby Atmos with
  them over a 44.1 kHz connection. The same headphones work at 48 kHz. Windows shows the
  rate in the properties of the device, under *Format*. Otherwise, use a cable.
- TrueHD Atmos tracks have no height objects on speakers and headphones: Windows cannot
  decode them. They are sent as they are over HDMI.
- The player decodes to 5.1 while the equalizer or another audio filter is on, and while
  the speed is changed: these cannot act on Atmos objects.
- Profile 7 (UHD Blu-ray) uses the base layer and its Dolby Vision metadata, but not the
  enhancement layer. Where that layer is a track of its own, as on the discs themselves,
  the video plays as HDR10.
- AV1 and profile 7 were tested with short clips only, some of them converted from other
  profiles.
- libplacebo can still drop pictures with 4K video at 120 fps.
- *Generate HDR from SDR* needs an NVIDIA graphics card that supports it.

## Requirements

64-bit Windows 10 or 11, and a graphics card that supports Direct3D 11. Dolby Vision
looks best on an HDR display with HDR turned on in the Windows settings.

### What you need for Dolby Vision and Atmos

NitPlayer plays these videos without anything else. These parts of Windows add to it:

| | What it adds | Without it |
|---|---|---|
| [Dolby Vision Extensions](https://apps.microsoft.com/detail/9PLTG1LWPHLF) | Dolby's own processing of Dolby Vision, for profiles 5 and 8 | Dolby Vision is played with libplacebo, which is included |
| [Dolby Access](https://apps.microsoft.com/detail/9N0866FS04W8) | Dolby Atmos as the spatial sound of your headphones or speakers | Atmos tracks are played as 5.1 |
| Dolby Digital Plus decoder | The Atmos objects of the track. Many computers come with it. | Atmos tracks are played as 5.1 |

Dolby Access is free to install, but Dolby Atmos for Headphones has to be bought after a
trial. Atmos over HDMI needs none of these: the receiver or soundbar decodes the sound.

### Settings folder

The installed player keeps its settings in `%APPDATA%\NitPlayer`, apart from those of VLC.

## Building

You need Linux, or WSL on Windows, with Docker. Then run:

```sh
nitplayer/build-player.sh
```

It downloads VideoLAN's build image and prebuilt libraries, and puts the player in
`nitplayer/dist`. Allow about 30 GB of free space. Later builds only redo what changed.

To make the installer and the portable ZIP in `nitplayer/packages`, run:

```sh
nitplayer/package.sh 1.0.0
```

`nitplayer/test-playback.ps1` and `nitplayer/test-controls.ps1` play a file and save screenshots
of the result, to check a build.

## Source code

The code is VLC's, with our changes as separate commits on top of it. The main parts:

| Path | Contents |
|---|---|
| `modules/video_output/win32/d3d11_dovi*` | The Dolby Vision engines |
| `modules/audio_output/` | Audio output and Atmos |
| `modules/packetizer/a52.h` | Atmos detection |
| `contrib/src/` | Build recipes and sources of the libraries |

The original description of VLC is in [README-VLC.md](README-VLC.md).

## License

GPL version 2 or later, like VLC. See [COPYING](COPYING), [COPYING.LIB](COPYING.LIB)
for the engine, and [AUTHORS](AUTHORS) for the people who made VLC.

VLC and VideoLAN are trademarks of VideoLAN. Dolby, Dolby Vision and Dolby Atmos are
trademarks of Dolby Laboratories.
