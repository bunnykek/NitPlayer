# Features added to VLC

NitPlayer plays everything that VLC 4 plays. This page lists what it adds or fixes.
For installation and known limits, see the [README](README.md).

## At a glance

| | VLC 4 (development version) | NitPlayer |
|---|---|---|
| Dolby Vision on Windows | Shown without its Dolby Vision data. Profile 5 has wrong colors. | Played, on HDR and SDR displays |
| Dolby Atmos on speakers and headphones | Mixed down to 5.1 | Objects played at their own positions, with Dolby Digital Plus |
| Dolby Atmos over HDMI | Sent as plain Dolby Digital Plus | Announced as Atmos to the receiver |
| Format of the picture and sound | Codec names in a separate window | Shown in the control bar, details in that window too |
| 120 fps video | Many dropped pictures | Far fewer dropped pictures |

## Picture

### Dolby Vision

- **Profiles**: 5, 7, 8.1 and 8.4 (HEVC), and 10 (AV1). Profile 7 uses the base layer and
  its Dolby Vision metadata, but not the enhancement layer.
- **Two engines**:
  - **Dolby extension**: the one that Windows' own player uses, if it is installed
    (*Dolby Vision Extensions* in the Microsoft Store). It handles profiles 5 and 8.
  - **libplacebo**: open source and included. It handles all of the profiles above.
- **Hardware and software decoding** both work.
- **Files that do not announce Dolby Vision** are recognized from the video itself. This
  is common with transport streams, raw HEVC and files remuxed by older tools.
- **SDR displays** get a picture converted from Dolby Vision, with the right colors.

### HDR

- **HDR output setting**: follow the display, always HDR, always SDR, or generate HDR
  from SDR video (on NVIDIA graphics cards that support it).
- **Follows the display**: the picture adapts when HDR is turned on or off in Windows, or
  when the window moves to another display.

### High frame rates

- **Smoother 120 fps video**: pictures are shown on time, instead of being dropped because
  of the coarse default timer of Windows or a slow first picture.

## Sound

### Dolby Atmos

- **Speakers and headphones**: when the spatial sound of Windows is set to *Dolby Atmos*,
  the objects of Dolby Digital Plus tracks are played at their own positions, height
  included. Ordinary wired headphones work, with *Dolby Atmos for Headphones*.
- **HDMI receivers and soundbars**: Dolby Digital Plus with Atmos is announced as such,
  and TrueHD with a high bit rate, as Atmos can have, is packed correctly. This has not
  been confirmed on a real receiver yet.

### Dolby and DTS output

- **Choice of output**: automatic, sent undecoded to the device, or decoded by the player.
  *Auto* sends it undecoded over HDMI and S/PDIF only.
- **Sound at other speeds**: audio that is normally sent undecoded is decoded while the
  speed is changed. It was silent before.
- **No more crackling surround sound**: channels were swapped in the middle of the sound.

## Controls

### Format in the control bar

The control bar shows what is really being played, next to the time. Point at it for
details, such as the Dolby Vision profile and the engine.

| Picture | Meaning |
|---|---|
| `Dolby Vision` | Dolby Vision, shown in HDR |
| `Dolby Vision → SDR` | Dolby Vision, converted because the output is SDR |
| `HDR10`, `HLG` | HDR without Dolby Vision, also with `→ SDR` |
| `SDR` | Standard video |
| `SDR → HDR` | HDR generated from standard video |

| Sound | Meaning |
|---|---|
| `Dolby Atmos` | The Atmos objects are played, or the Atmos stream is sent to the device |
| `Dolby Atmos → 5.1` | The track has Atmos, but only its channels are played |
| `Dolby Digital Plus 5.1`, `AAC Stereo`, ... | Codec and channels of any other track |

The codec information window (*Tools > Codec Information*, or Ctrl+J) has the same, with
the details, under *Now playing*. Below it, the description of the file now tells the
Dolby Vision profile and Dolby Atmos. It no longer shows BT.709 colors for profile 5,
whose colors are in a format of Dolby.

<img src="doc/images/codec-information.png" width="560" alt="Codec information window, with what is playing now above the details of the video stream">

### Settings

They are in the menus, where they apply at once to what is playing, and in the
preferences, where they are kept.

| Setting | Menu | Choices |
|---|---|---|
| Dolby Vision | Video | Auto, Dolby extension, libplacebo, Off |
| HDR output | Video | Auto, Always HDR, Always SDR, Generate HDR from SDR |
| Dolby and DTS audio | Audio | Auto, Send to the device (Atmos), Send to the device (AC-3 and DTS only), Decode without Dolby Atmos |

A message appears on the video when a choice cannot be used, for example when the Dolby
extension is not installed.

The command line interface has them too, as the `vdolby`, `vhdr` and `apass` commands.

### Accent color

The sliders, buttons, icons and selected items are purple. *Preferences > Interface >
Accent color* changes them to blue, teal, green, yellow, orange, red, pink, or the color
chosen in Windows. The new color is shown right away, in the menus and dialogs too, and
each color has a shade for the dark theme and another one for the light theme.

Any other color can be set on the command line or in the configuration file, for example
`--qt-accent-color=#00C2FF`.

## Other changes

- **Closes properly**: the process no longer stays in the background after the window is
  closed.
- **Lives beside VLC**: it has its own name, icon and settings, and does not change the
  file associations of VLC.
- **Installer without administrator rights**, which removes only its own files.
- **Portable version**: keeps the settings in the `portable` folder next to the player.
- **No update check**: the one of VLC is turned off, since it would offer VLC.
